#include "pch.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSession.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Base/PathRemovalType.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetPackIndex.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetSearchOrder.h"
#include "Engine/Data/Content/IAssetTypeSource.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Content/Pack/PackReader.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/Rendering/Graphics/Material/MaterialTagIndex.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/Pack/PackStorageSettings.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModAllowList.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModPackBuilder.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModResolver.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSupportSettings.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    /** @brief `-gv_modList=a,b`: 이 세션에 켤 모드 id(쉼표로 가른다). 비면 모드 없이 돈다. 배포 구성에도 있다 — 모드를 고르는 것은 플레이어다. */
    SW_GLOBAL_VARIABLE( sw::GlobalString, gv_modList, "", "이 세션에 켤 모드 id 목록 (쉼표로 가른다, 비우면 모드 없음)" );

    namespace
    {
        struct ModSessionInternal
        {
            static constexpr const utf8* kInstallFolderName       = "Mods";      ///< 패키지(실행 파일 폴더) 아래 모드 설치 폴더. 캐시 아래 소스 모드를 묶은 팩 폴더 이름이기도 하다
            static constexpr const utf8* kSourceTreeInstallFolder = "Test/Mods"; ///< 저장소의 설치 폴더(프로젝트 루트 기준). 시연 모드는 시나리오 · 테스트 자료다
            static constexpr const utf8* kExportFolderName        = "ModPacks";  ///< 산출물 폴더 아래 배포용 묶은 모드 폴더(`mod.pack`)

            /**
             * @brief 팩 안 색인 파일 @p fileName 을 읽어 `TIndex::parseText` 로 풉니다. 못 읽거나 깨졌으면 이유를 남기고 빈 값이다.
             * @details 항목 크기 상한을 `validatePack` 의 항목 훑기가 먼저 본 뒤에만 부른다(상한을 넘는 색인을 통째로 읽지 않는다).
             */
            template <typename TIndex>
            [[nodiscard]] static optional<TIndex> readPackIndex( const PackReader& reader, string_view fileName, string_view packPath )
            {
                vector<uint8> bytes;
                if ( reader.readFile( fileName, ByteRange::whole(), bytes ) == false )
                {
                    SW_LOG_ERROR_ID( "ModSession.IndexUnreadable", "Mod pack '%#': '%#' could not be read", packPath, fileName );
                    return nullopt;
                }
                expected<TIndex> index = TIndex::parseText( StringUtil::viewBytes( bytes ), packPath );
                if ( index.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModSession.IndexMalformed", "Mod pack '%#': '%#' is malformed - %#", packPath, fileName, index.error() );
                    return nullopt;
                }
                return std::move( *index );
            }

            /**
             * @brief 팩의 애니메이션 클립 @p entryPath 가 엔진이 블롭을 끝까지 검사하는 코덱(원본 코덱)의 것이면 true 입니다. 읽지 못하는 클립도 false 다.
             * @details ACL 블롭은 클립 읽기가 머리 · 크기 · 해시까지만 본다(`ACLAnimationCodec::readTrackCount`). 그 뒤 ACL 디코더는 블롭 안의 오프셋 · 비트 수를 믿고 읽으므로,
             *          해시를 다시 맞춘 꾸민 블롭은 버퍼 밖을 읽게 한다. 원본 코덱은 표본 수 × 트랙 수가 바이트 수와 맞는지 엔진이 검사한다(`RawAnimationCodec::readTrackCount`).
             *          모드는 임포트 규칙의 `animationCodec="raw"` 로 클립을 만든다. 항목 크기 상한을 `validatePack` 의 훑기가 먼저 본 뒤에만 부른다.
             */
            [[nodiscard]] static bool isCheckedCodecClip( const PackReader& reader, const string& entryPath )
            {
                vector<uint8> bytes;
                AnimationClip clip;
                const bool    bRead = reader.readFile( entryPath, ByteRange::whole(), bytes ) && clip.readFromBytes( bytes.data(), bytes.size(), entryPath );
                return bRead && clip.getCodecID() == AnimationCodecID::Raw;
            }

            /**
             * @brief 모드 팩 색인(`assetindex.xml`)이 모드 자기 에셋만 담는지 봅니다 — 경로는 `mods/<id>/` 아래 팩에 든 파일이고, GUID 는 이미 풀리는 것(기본 · 다른 모드)이 아니어야 한다.
             * @details 색인은 GUID → 경로를 바꾸므로, 검사 없이 받으면 모드가 밝히지 않은 덮어쓰기(`<Override>` 밖)로 기본 에셋을 자기 파일로 돌릴 수 있다.
             */
            static bool isModIndexOwnContent( const AssetPackIndex& index, string_view packPath, string_view packRoot, const unordered_set<string>& uniqueEntryPath,
                                              vector<string>& outListClaimedGUID )
            {
                for ( const AssetIndexEntry& entry : index._listEntry )
                {
                    if ( AssetPaths::isUnderDomain( entry._assetID, packRoot ) == false || ContainerUtil::contains( uniqueEntryPath, entry._assetID ) == false )
                    {
                        SW_LOG_ERROR_ID( "ModSession.IndexOutsideMod", "Mod pack '%#': index maps a GUID to '%#', which is not a file of this pack under '%#/'", packPath, entry._assetID, packRoot );
                        return false;
                    }
                    if ( AssetIndex::resolve( entry._guid ).has_value() )
                    {
                        SW_LOG_ERROR_ID( "ModSession.IndexRedirectsAsset", "Mod pack '%#': index maps '%#' to an already known GUID - a mod replaces an existing asset only by a declared <Override>",
                                         packPath, entry._assetID );
                        return false;
                    }
                    outListClaimedGUID.push_back( AssetIndex::makeReferenceText( entry._guid ) );
                }
                // 정체성 넘김(`from` → `to`)도 GUID 를 차지한다. 이미 풀리는 GUID 를 넘기면 밝히지 않은 덮어쓰기다.
                for ( const AssetIdentityRedirect& redirect : index._listRedirect )
                {
                    if ( AssetIndex::resolve( redirect._from ).has_value() )
                    {
                        SW_LOG_ERROR_ID( "ModSession.IndexRedirectsAsset", "Mod pack '%#': index forwards the known GUID '%#' - a mod replaces an existing asset only by a declared <Override>",
                                         packPath, redirect._from.toString() );
                        return false;
                    }
                    outListClaimedGUID.push_back( AssetIndex::makeReferenceText( redirect._from ) );
                }
                return true;
            }

            /**
             * @brief 모드 팩의 머티리얼 태그 색인(`materialindex.xml`)이 이 팩이 담은 머티리얼만 적는지 봅니다 — 줄은 모드 자기 머티리얼이거나 밝힌 덮어쓰기(`<Override>`)여야 한다.
             * @details 색인은 도메인 색인 뒤 층이라 같은 참조의 기본 줄을 이긴다(`MaterialTagIndex::loadMounted`). 검사 없이 받으면 밝히지 않은 기본 머티리얼의 태그를 바꿀 수 있다.
             *          GUID 참조는 이 팩의 에셋 색인 @p identity 에 든 것(자기 에셋)이나, 이미 풀리는 GUID 가 가리키는 밝힌 덮어쓰기여야 하고, 경로 참조는 팩에 든 자기 파일 · 밝힌 덮어쓰기여야 한다.
             */
            static bool isModMaterialIndexOwnContent( const MaterialTagIndex& index, const optional<AssetPackIndex>& identity, string_view packPath, string_view packRoot,
                                                      const unordered_set<string>& uniqueEntryPath, const unordered_set<string>& uniqueOverride )
            {
                // 이 팩의 자기 에셋 GUID(참조 글). 에셋 색인은 `isModIndexOwnContent` 가 이미 검사했다.
                unordered_set<string> uniqueOwnReference;
                for ( size_t entryIndex = 0; identity.has_value() && entryIndex < identity->_listEntry.size(); ++entryIndex )
                {
                    uniqueOwnReference.insert( AssetIndex::makeReferenceText( identity->_listEntry[entryIndex]._guid ) );
                }
                for ( const MaterialTagEntry& entry : index._listEntry )
                {
                    const optional<AssetGUID> guid = AssetIndex::parseReferenceText( entry._reference );
                    bool                      bOwned{ false };
                    if ( guid.has_value() )
                    {
                        const optional<string> basePath = AssetIndex::resolve( *guid );
                        bOwned                          = ContainerUtil::contains( uniqueOwnReference, entry._reference ) || ( basePath.has_value() && ContainerUtil::contains( uniqueOverride, *basePath ) );
                    }
                    else
                    {
                        bOwned = ContainerUtil::contains( uniqueEntryPath, entry._reference ) && ( AssetPaths::isUnderDomain( entry._reference, packRoot ) || ContainerUtil::contains( uniqueOverride, entry._reference ) );
                    }
                    if ( bOwned == false )
                    {
                        SW_LOG_ERROR_ID( "ModSession.MaterialIndexOutsideMod", "Mod pack '%#': material index line '%#' is neither a material of this mod nor a declared <Override>", packPath,
                                         entry._reference );
                        return false;
                    }
                }
                return true;
            }

            /** @brief 내용 요약이 팩 파일을 나눠 읽는 조각 크기입니다. 요약의 정의에 든다 — 바꾸면 모든 허용 목록의 값이 바뀐다. */
            static constexpr uint64 kDigestChunkBytes = static_cast<uint64>( constant::memory::kBytesPerMegabyte );

            /**
             * @brief 팩 파일 @p packPath(@p fileSize 바이트)의 내용 요약 = SHA-256( 조각마다 SHA-256 을 차례로 이은 바이트 )입니다(BitTorrent 조각 해시 목록과 같은 꼴).
             * @details 허용 목록이 출처를 이 값으로 믿으므로 골라 만든 충돌이 없는 해시여야 한다(FNV-1a 64 는 같은 값의 다른 팩을 만들 수 있다). 보안 제공자의 SHA-256 은
             *          한 버퍼만 받아 조각 요약을 다시 요약한다 — 팩을 한 벡터로 들지 않는다. 제공자가 없거나 읽기 · 요약이 지면 false 다(약한 해시로 물러서지 않는다).
             */
            [[nodiscard]] static bool tryComputePackDigest( const AbsolutePath& packPath, uint64 fileSize, PackDigest& outDigest )
            {
                INetSecurityProvider* const pProvider = GameInstanceSubsystem::findSubsystem<INetSecurityProvider>();
                if ( pProvider == nullptr )
                    return false;
                vector<uint8> chunk;
                vector<uint8> listChunkDigest;
                for ( uint64 offset = 0; offset < fileSize; offset += kDigestChunkBytes )
                {
                    const uint64 size = MathUtil::min( kDigestChunkBytes, fileSize - offset );
                    PackDigest   chunkDigest;
                    const bool   bHashed = FileUtil::readFile( packPath, chunk, ByteRange{ offset, size } ).has_value() && chunk.size() == size &&
                                           pProvider->tryComputeSHA256( chunk.data(), static_cast<int32>( chunk.size() ), chunkDigest._arrByte );
                    if ( bHashed == false )
                        return false;
                    listChunkDigest.insert( listChunkDigest.end(), chunkDigest._arrByte, chunkDigest._arrByte + kPackDigestSize );
                }
                // 조각 요약 목록은 1 MiB 마다 32 바이트라 int32 를 넘으려면 팩이 64 TiB 를 넘어야 한다(크기 상한 `_maxPackBytes` 가 먼저 막는다).
                return listChunkDigest.size() <= static_cast<size_t>( MathUtil::kMaxInt32 ) &&
                       pProvider->tryComputeSHA256( listChunkDigest.data(), static_cast<int32>( listChunkDigest.size() ), outDigest._arrByte );
            }

            /** @brief 게임 팩 @p packRoot 의 모드 지원 설정을 읽습니다. 설정 경로가 없거나 읽지 못하면 이유를 남기고 false 다. */
            [[nodiscard]] static bool loadSettings( string_view packRoot, ModSupportSettings& outSettings )
            {
                string               settingsPath;
                const expected<void> path = GamePackDataUtil::tryMakeTypePath( packRoot, ModSupportSettings::kDataType, settingsPath );
                if ( path.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModSession.NoSettingsPath", "The game has no mod support settings path: %#", path.error() );
                    return false;
                }
                return ModSupportSettings::loadFromAsset( AssetID{ settingsPath }, outSettings );
            }

            /** @brief @p sourceFolder 를 쿠커와 같은 저장 방식(엔진 데이터라 배포본에도 있다)으로 @p packPath 에 묶습니다. */
            [[nodiscard]] static bool buildPack( const AbsolutePath& sourceFolder, const AbsolutePath& packPath, const ModSupportSettings& settings )
            {
                PackStorageSettings storage;
                return storage.loadFromAsset( AssetID{ GameInstanceSubsystem::getSubsystem<EngineDefaultAssets>()._packStorage.get() } ) && ModPackBuilder::buildFromFolder( sourceFolder, packPath, settings, storage );
            }

            /** @brief @p listPath 를 처음 나온 순서로 훑어 @p inoutUniquePath 에 없던 경로만 @p inoutListPath 끝에 더합니다. 집합으로 보므로 목록을 다시 훑지 않는다(경로 수의 제곱을 피한다). */
            static void appendFirstSeen( const vector<string>& listPath, unordered_set<string>& inoutUniquePath, vector<string>& inoutListPath )
            {
                for ( const string& path : listPath )
                {
                    if ( inoutUniquePath.insert( path ).second )
                        inoutListPath.push_back( path );
                }
            }
        };
    } // namespace

    ModSession::ModSession( AssetManager& assets )
        : _assets{ assets }
        , _listMountedPackPath{}
        , _listBuiltPackPath{}
        , _listOverridePath{}
        , _listLayerPath{}
        , _listPreviousLayerRoot{}
        , _listTypePackRoot{}
        , _declaredNames{}
        , _digest{}
        , _bApplied{ 0 }
        , _bLayersSet{ 0 }
        , _reserved{ 0 }
    {
    }

    ModSession::~ModSession()
    {
        release();
    }

    AbsolutePath ModSession::getInstallFolder()
    {
        return makeInstallFolder( ProcessRoots::get() );
    }

    AbsolutePath ModSession::makeInstallFolder( const ProcessRoots& roots )
    {
        // 사용자 결정 ffdb3912e4: 패키지 · Android 는 실행 파일 옆 `Mods/`(사용자가 넣는 자리), 저장소는 `Test/Mods/` 다. 맨 위 `Mods/` 는 두지 않는다(시연 모드는 리소스가 아니라 테스트 자료).
        return roots._bSourceTree ? roots._project.join( ModSessionInternal::kSourceTreeInstallFolder ) : roots._binary.join( ModSessionInternal::kInstallFolderName );
    }

    bool ModSession::exportPackedMod( string_view id, string_view packRoot, AbsolutePath& outFolder )
    {
        outFolder = {};
        // id 는 바깥 입력이다 — 형식이 맞아야 경로로 쓴다(`..` · 구분자 · 대문자가 없다).
        if ( ModManifest::isValidID( id ) == false )
        {
            SW_LOG_ERROR_ID( "ModSession.ExportBadID", "mod.pack: '%#' is not a mod id (lowercase letters, digits and _)", string( id ) );
            return false;
        }
        ModSupportSettings settings;
        if ( ModSessionInternal::loadSettings( packRoot, settings ) == false )
            return false;
        ModSessionRequest request;
        request._installFolder = getInstallFolder();
        request._listEnabledID = { string( id ) };
        vector<ModManifest> listManifest;
        if ( loadManifests( request, settings, listManifest ) == false ) // id 와 폴더 이름 · 매니페스트 크기 · 형식을 마운트와 같은 길로 본다
            return false;
        const AbsolutePath modFolder    = request._installFolder.join( id );
        const AbsolutePath sourceFolder = modFolder.join( ModPackBuilder::kSourceFolderName );
        if ( FileUtil::isFolder( sourceFolder ) == false )
        {
            SW_LOG_ERROR_ID( "ModSession.ExportNoSource", "mod.pack: '%#' has no %#/ source folder to pack", string( id ), ModPackBuilder::kSourceFolderName );
            return false;
        }
        const AbsolutePath exportFolder = ProcessRoots::get()._output.join( ModSessionInternal::kExportFolderName ).join( id ); // `<Bin>/ModPacks/<id>` — 배포 패키지 스크립트(`Scripts/packaging/build_package.py --mods`)가 여기서 베낀다
        const AbsolutePath packPath     = exportFolder.join( ModPackBuilder::kPackFileName );
        const AbsolutePath manifestPath = exportFolder.join( ModManifest::kFileName );
        const bool         bExported    = FileUtil::ensureFolderExists( exportFolder ).has_value() && ModSessionInternal::buildPack( sourceFolder, packPath, settings ) &&
                                          FileUtil::copyFile( modFolder.join( ModManifest::kFileName ), manifestPath ).has_value();
        if ( bExported == false )
        {
            (void)FileUtil::removeFile( packPath ); // 반쯤 쓴 배포 형태를 남기지 않는다(패키지가 베끼지 않게)
            (void)FileUtil::removeFile( manifestPath );
            SW_LOG_ERROR_ID( "ModSession.ExportFailed", "mod.pack: '%#' could not be packed into %#", string( id ), exportFolder.str() );
            return false;
        }
        outFolder = exportFolder;
        SW_LOG_INFO_ID( "ModSession.Exported", "Mod '%#' packed for shipping: %#", string( id ), exportFolder.str() );
        return true;
    }

    bool ModSession::applyForGame( const ContentPreparationKey& token, string_view packRoot )
    {
        ModSessionRequest request;
        request._listEnabledID = StringUtil::splitToStrings( gv_modList.get(), ",", StringUtil::kSplitTrimDropEmpty ); // 쉼표 목록을 id 로 가른다(형식 검사는 `loadManifests` 가 한다)
        if ( request._listEnabledID.empty() )
            return true;
        ModSupportSettings settings;
        if ( ModSessionInternal::loadSettings( packRoot, settings ) == false )
            return false;
        request._installFolder = getInstallFolder();
        request._buildFolder   = ProcessRoots::get()._cache.join( ModSessionInternal::kInstallFolderName );
        // 빌드가 아니라 이 프로세스가 선 역할로 가른다 — 클라이언트 코드를 함께 담은 개발 구성의 Server 도 운영자가 설치 폴더에 둔 목록에 맞는 모드만 올린다.
        request._role = GameInstanceSubsystem::getSubsystem<AssetTags>().capture().contains( AssetTags::kTargetAxis, AssetTags::kServerTarget ) ? ModSessionRole::DedicatedServer : ModSessionRole::Local;
        ModAllowList allowList;
        if ( request._role == ModSessionRole::DedicatedServer )
        {
            if ( ModAllowList::loadFile( request._installFolder.join( ModAllowList::kFileName ), allowList ) == false )
                return false;
            request._pAllowList = &allowList;
        }
        return apply( token, request, settings );
    }

    bool ModSession::apply( const ContentPreparationKey& /*token*/, const ModSessionRequest& request, const ModSupportSettings& settings )
    {
        // 증표는 부를 수 있는 자리만 정한다
        if ( _bApplied != 0 )
        {
            SW_LOG_ERROR_ID( "ModSession.AppliedTwice", "The mod set is fixed when the session starts - apply is called once per session" );
            return false;
        }
        _bApplied = 1;
        if ( request._listEnabledID.empty() )
            return true;
        if ( request._role == ModSessionRole::DedicatedServer && request._pAllowList == nullptr )
        {
            SW_LOG_ERROR_ID( "ModSession.NoAllowList", "A dedicated server mounts mods only from an allow list (%#), and none was given", ModAllowList::kFileName );
            return false;
        }

        vector<ModManifest> listManifest;
        vector<size_t>      listOrder;
        if ( loadManifests( request, settings, listManifest ) == false || ModResolver::tryResolveOrder( listManifest, settings, listOrder ) == false )
            return false;

        // 팩을 모두 준비 · 검사한 뒤에야 올린다 — 반쯤 올린 구성을 만들지 않는다.
        vector<AbsolutePath>   listPackPath;
        vector<ModDigestEntry> listEntry;
        // 검사는 마운트 전이라 `AssetIndex::resolve` 가 다른 모드의 GUID 를 보지 못한다. 두 모드가 같은 GUID 를 차지하면 색인을 다시 지을 때 뒤 팩이 말없이 이긴다.
        unordered_set<string> uniqueClaimedGUID;
        for ( const size_t manifestIndex : listOrder )
        {
            const ModManifest& manifest = listManifest[manifestIndex];
            AbsolutePath       packPath;
            ModDigestEntry     entry;
            vector<string>     listClaimedGUID;
            if ( preparePack( request, manifest, settings, packPath ) == false || validatePack( packPath, manifest, settings, entry._contentHash, listClaimedGUID ) == false )
            {
                release();
                return false;
            }
            for ( const string& guid : listClaimedGUID )
            {
                if ( uniqueClaimedGUID.insert( guid ).second == false )
                {
                    SW_LOG_ERROR_ID( "ModSession.GUIDClaimedTwice", "Mod '%#' claims asset GUID '%#', which another enabled mod already claims", manifest._id, guid );
                    release();
                    return false;
                }
            }
            entry._id      = manifest._id;
            entry._version = manifest._version;
            listEntry.push_back( std::move( entry ) );
            listPackPath.push_back( std::move( packPath ) );
        }
        const ModSetDigest digest = ModSetDigest::make( std::move( listEntry ) );
        if ( request._pAllowList != nullptr && request._pAllowList->validateDigest( digest ) == false )
        {
            release();
            return false;
        }

        PackManager& packs        = _assets.getContentMount().getPackManager();
        const int32  basePriority = packs.getTopPriority();
        for ( size_t orderIndex = 0; orderIndex < listPackPath.size(); ++orderIndex )
        {
            const int32 priority = basePriority + AssetSearchOrder::kStep * static_cast<int32>( orderIndex + 1 );
            if ( packs.mountPatchPack( listPackPath[orderIndex], priority, {} ) == false )
            {
                SW_LOG_ERROR_ID( "ModSession.MountFailed", "Mod pack '%#' could not be mounted", listPackPath[orderIndex].str() );
                release();
                return false;
            }
            _listMountedPackPath.push_back( listPackPath[orderIndex] );
        }
        // 모드 팩의 매니페스트도 종류 표에 든다 — 색인을 다시 지을 때 표가 그 팩까지 다시 짓는다.
        IAssetTypeSource& types = GameInstanceSubsystem::getSubsystem<IAssetTypeSource>();
        for ( const size_t manifestIndex : listOrder )
        {
            _listTypePackRoot.push_back( ModManifest::makePackRoot( listManifest[manifestIndex]._id ) );
            types.addPackRoot( _listTypePackRoot.back() );
        }
        // 모드 팩이 덮은 도메인 색인까지 GUID 참조가 보게 색인을 다시 짓는다 — 못 지으면 모드를 들이지 않는다.
        if ( _assets.getContentMount().rebuildAssetIndex() == false )
        {
            SW_LOG_ERROR_ID( "ModSession.AssetIndexFailed", "The asset index could not be rebuilt with the mod packs - the mods are not applied" );
            release();
            return false;
        }
        // 모드 팩의 선언 표를 게임 팩과 같은 이름(`*.tags.xml` · `*.flags.xml`)으로 올린다 — 층으로 얹는 표가 모드의 태그 · 플래그를 읽기 전에.
        for ( const size_t manifestIndex : listOrder )
        {
            if ( DeclarationCatalogSubsystem::declarePack( ModManifest::makePackRoot( listManifest[manifestIndex]._id ), _declaredNames ) == false )
            {
                release();
                return false;
            }
        }
        vector<string> listLayerRoot = GameInstanceSubsystem::getSubsystem<AssetComposition>().getLayers();
        // 경로마다 모은 목록을 훑지 않는다(켠 모드들의 덮어쓰기 · 층 수의 제곱). 목록은 처음 나온 순서다.
        unordered_set<string> uniqueOverridePath;
        unordered_set<string> uniqueLayerPath;
        for ( const size_t manifestIndex : listOrder )
        {
            const ModManifest& manifest = listManifest[manifestIndex];
            ModSessionInternal::appendFirstSeen( manifest._listOverride, uniqueOverridePath, _listOverridePath );
            ModSessionInternal::appendFirstSeen( manifest._listLayer, uniqueLayerPath, _listLayerPath );
            if ( manifest._listLayer.empty() == false )
                listLayerRoot.push_back( ModManifest::makeLayerRoot( manifest._id ) );
        }
        // 모드 층은 게임 팩의 층 위에 모드 순서대로 얹는다 — 뒤(우선순위가 높은) 모드의 차이가 나중에 얹혀 이긴다.
        if ( _listLayerPath.empty() == false )
        {
            _listPreviousLayerRoot = GameInstanceSubsystem::getSubsystem<AssetComposition>().getLayers();
            if ( GameInstanceSubsystem::getSubsystem<AssetComposition>().setLayers( listLayerRoot ) == false )
            {
                release();
                return false;
            }
            _bLayersSet = 1;
        }

        // 덮어쓰거나 층을 얹은 에셋을 이미 쥔 캐시는 다시 읽힌다. 제자리로 다시 읽지 못하는 캐시가 쥐었으면 옛 내용을 계속 내주므로 거절한다(모드를 더 일찍 적용해야 한다).
        vector<string> listStale;
        (void)_assets.getCacheRegistry().reloadChangedPaths( makeChangedPaths(), listStale ); // 다시 읽은 수는 쓰지 않는다 — 못 읽은 것은 listStale 이 말한다
        if ( listStale.empty() == false )
        {
            for ( const string& path : listStale )
            {
                SW_LOG_ERROR_ID( "ModSession.OverrideAlreadyLoaded", "Mod override '%#' was already loaded by a cache that cannot reload it in place - apply mods before that resource loads",
                                 path );
            }
            release();
            return false;
        }

        _digest = digest;
        SW_LOG_INFO_ID( "ModSession.Applied", "Mods applied: %# [%#] config %#", _digest._listEntry.size(), _digest.toText(), _digest._configHash );
        return true;
    }

    vector<string> ModSession::makeChangedPaths() const
    {
        vector<string>        listPath;
        unordered_set<string> uniquePath;
        ModSessionInternal::appendFirstSeen( _listOverridePath, uniquePath, listPath );
        ModSessionInternal::appendFirstSeen( _listLayerPath, uniquePath, listPath );
        return listPath;
    }

    void ModSession::release()
    {
        DeclarationCatalogSubsystem::removeNames( _declaredNames );
        // 층을 먼저 되돌린다 — 팩을 내린 뒤의 다시 읽기가 사라진 층 뿌리를 보지 않게.
        if ( _bLayersSet != 0 && GameInstanceSubsystem::getSubsystem<AssetComposition>().setLayers( _listPreviousLayerRoot ) == false )
            SW_LOG_ERROR_ID( "ModSession.LayersNotRestored", "The asset layers before the mods could not be restored - the next session may still see mod layers" );
        _bLayersSet = 0;
        _listPreviousLayerRoot.clear();
        PackManager& packs = _assets.getContentMount().getPackManager();
        for ( auto it = _listMountedPackPath.rbegin(); it != _listMountedPackPath.rend(); ++it )
        {
            if ( packs.unmountPack( *it ) == false )
                SW_LOG_ERROR_ID( "ModSession.UnmountFailed", "Mod pack '%#' was not mounted when the session released it", it->str() );
        }
        const bool bHadMounts = _listMountedPackPath.empty() == false;
        _listMountedPackPath.clear();
        // 모드 팩 매니페스트를 종류 표에서 뺀다 — 아래 색인 다시 짓기가 표를 다시 짓게 한다.
        if ( IAssetTypeSource* const pTypes = GameInstanceSubsystem::findSubsystem<IAssetTypeSource>() )
        {
            for ( const string& packRoot : _listTypePackRoot )
            {
                pTypes->removePackRoot( packRoot );
            }
            if ( bHadMounts == false && _listTypePackRoot.empty() == false )
                pTypes->invalidate(); // 색인을 다시 짓지 않는 길이다
        }
        _listTypePackRoot.clear();
        // 모드 팩이 덮었던 색인 줄을 걷는다 — 다음 세션의 GUID 참조가 내린 팩의 경로로 풀리지 않게.
        if ( bHadMounts && _assets.getContentMount().rebuildAssetIndex() == false )
            SW_LOG_ERROR_ID( "ModSession.AssetIndexNotRestored", "The asset index could not be rebuilt after the mod packs were unmounted - GUID references may resolve to unmounted mod paths" );
        if ( bHadMounts )
        {
            // 덮어썼던 에셋을 쥔 캐시는 기본 내용으로 다시 읽힌다 — 다음 세션이 모드 내용을 보지 않게.
            vector<string> listStale;
            (void)_assets.getCacheRegistry().reloadChangedPaths( makeChangedPaths(), listStale ); // 다시 읽은 수는 쓰지 않는다 — 못 읽은 것은 listStale 이 말한다
            for ( const string& path : listStale )
            {
                SW_LOG_ERROR_ID( "ModSession.OverrideStillHeld", "Mod override '%#' is still held by a cache that cannot reload it - the next session would see the mod's content", path );
            }
        }
        _listOverridePath.clear();
        _listLayerPath.clear();
        vector<uint8> listBuiltRemoved;
        (void)engine::PathRemovalUtil::removePaths( _listBuiltPackPath, engine::PathRemovalType::File, listBuiltRemoved );
        for ( size_t index = 0; index < _listBuiltPackPath.size(); ++index )
        {
            if ( listBuiltRemoved[index] == SW_FALSE )
                SW_LOG_WARNING_ID( "ModSession.BuiltPackKept", "The mod pack built for this session could not be removed: %#", _listBuiltPackPath[index].str() );
        }
        _listBuiltPackPath.clear();
        _digest = ModSetDigest{};
    }

    bool ModSession::loadManifests( const ModSessionRequest& request, const ModSupportSettings& settings, vector<ModManifest>& outListManifest )
    {
        if ( request._listEnabledID.size() > settings._maxModCount )
        {
            SW_LOG_ERROR_ID( "ModSession.TooManyMods", "%# mods are requested, but the game allows at most %#", request._listEnabledID.size(), settings._maxModCount );
            return false;
        }
        for ( const string& id : request._listEnabledID )
        {
            // id 가 형식을 지켜야 경로를 만든다 — `..` · 구분자 · 드라이브가 든 id 는 설치 폴더 밖을 가리킬 수 있다.
            if ( ModManifest::isValidID( id ) == false )
            {
                SW_LOG_ERROR_ID( "ModSession.BadID", "Requested mod id '%#' must be 1 to %# characters of a-z, 0-9 and _", id, ModManifest::kMaxIDLength );
                return false;
            }
            const AbsolutePath manifestPath = request._installFolder.join( id ).join( ModManifest::kFileName );
            FileStat           manifestStat{};
            if ( FileUtil::tryGetFileStat( manifestPath, manifestStat ) == false )
            {
                SW_LOG_ERROR_ID( "ModSession.MissingMod", "Requested mod '%#' is not installed (no %#)", id, manifestPath.str() );
                return false;
            }
            if ( manifestStat._sizeBytes > settings._maxManifestBytes )
            {
                SW_LOG_ERROR_ID( "ModSession.ManifestTooLarge", "Mod manifest '%#' is %# bytes, more than %#", manifestPath.str(), manifestStat._sizeBytes, settings._maxManifestBytes );
                return false;
            }
            string text;
            if ( FileUtil::readTextFile( manifestPath, text ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "ModSession.CannotReadManifest", "Mod manifest '%#' could not be read", manifestPath.str() );
                return false;
            }
            ModManifest manifest;
            if ( ModManifest::parseXMLText( text, manifestPath.str(), manifest ) == false )
                return false;
            if ( manifest._id != id )
            {
                SW_LOG_ERROR_ID( "ModSession.IDMismatch", "Mod folder '%#' holds a manifest for '%#' - the folder name is the mod id", id, manifest._id );
                return false;
            }
            outListManifest.push_back( std::move( manifest ) );
        }
        return true;
    }

    bool ModSession::preparePack( const ModSessionRequest& request, const ModManifest& manifest, const ModSupportSettings& settings, AbsolutePath& outPackPath )
    {
        const AbsolutePath modFolder    = request._installFolder.join( manifest._id );
        const AbsolutePath packPath     = modFolder.join( ModPackBuilder::kPackFileName );
        const AbsolutePath sourceFolder = modFolder.join( ModPackBuilder::kSourceFolderName );
        FileStat           packStat{};
        const bool         bPacked = FileUtil::tryGetFileStat( packPath, packStat );
        const bool         bSource = FileUtil::isFolder( sourceFolder );
        if ( bPacked == bSource )
        {
            SW_LOG_ERROR_ID( "ModSession.PackShape", "Mod '%#' must have exactly one of %# (packed) and %#/ (source) - it has %#", manifest._id, ModPackBuilder::kPackFileName,
                             ModPackBuilder::kSourceFolderName, bPacked ? "both" : "neither" );
            return false;
        }
        if ( bPacked )
        {
            outPackPath = packPath;
            return true;
        }
        // 소스 모드는 개발 구성의 제작 반복용이다 — 배포 구성은 묶은 팩만 받는다(낱개 파일을 읽지 않는 규칙과 같다).
        if constexpr ( build::kShipping )
        {
            SW_LOG_ERROR_ID( "ModSession.SourceModInShipping", "Mod '%#' is a source folder - a packaged game loads only packed mods (%#)", manifest._id, ModPackBuilder::kPackFileName );
            return false;
        }
        if ( FileUtil::ensureFolderExists( request._buildFolder ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModSession.NoBuildFolder", "The mod build folder '%#' could not be created", request._buildFolder.str() );
            return false;
        }
        // 프로세스마다 다른 이름이다 — 시나리오 체인은 백엔드마다 자식 프로세스가 같은 폴더를 동시에 쓰고, 마운트한 팩은 열려 있어 바꿔 쓸 수 없다.
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "%#.%#.pack", manifest._id, Process::getCurrentProcessID() );
        const AbsolutePath builtPath = request._buildFolder.join( textBuilder.view() );
        if ( ModSessionInternal::buildPack( sourceFolder, builtPath, settings ) == false )
        {
            // 팩 쓰기는 임시에 써서 바꿔 끼우지만, 바꿔 끼운 뒤의 압축 다시 쓰기 · 요약이 지면 다 쓴 팩이 이 세션 목록 밖에 남는다(release 가 지우지 못한다).
            (void)FileUtil::tryRemoveFile( builtPath );
            return false;
        }
        _listBuiltPackPath.push_back( builtPath );
        outPackPath = builtPath;
        return true;
    }

    bool ModSession::validatePack( const AbsolutePath& packPath, const ModManifest& manifest, const ModSupportSettings& settings, PackDigest& outContentHash, vector<string>& outListClaimedGUID )
    {
        FileStat packStat{};
        if ( FileUtil::tryGetFileStat( packPath, packStat ) == false || packStat._sizeBytes > settings._maxPackBytes )
        {
            SW_LOG_ERROR_ID( "ModSession.PackTooLarge", "Mod pack '%#' is unreadable or larger than %# bytes", packPath.str(), settings._maxPackBytes );
            return false;
        }
        if ( ModSessionInternal::tryComputePackDigest( packPath, packStat._sizeBytes, outContentHash ) == false )
        {
            SW_LOG_ERROR_ID( "ModSession.CannotReadPack", "Mod pack '%#' could not be read or digested (SHA-256 needs the security provider)", packPath.str() );
            return false;
        }

        PackReader reader;
        if ( reader.open( GameInstanceSubsystem::getSubsystem<AssetPaths>().getFileSource(), packPath ) == false )
        {
            SW_LOG_ERROR_ID( "ModSession.NotAPack", "Mod pack '%#' is not a valid pack", packPath.str() );
            return false;
        }
        if ( reader.getMountDomain().empty() == false )
        {
            SW_LOG_ERROR_ID( "ModSession.PackHasDomain", "Mod pack '%#' names mount domain '%#' - a mod pack holds full asset paths (no domain)", packPath.str(), reader.getMountDomain() );
            return false;
        }
        if ( reader.getFileCount() > settings._maxEntryCount )
        {
            SW_LOG_ERROR_ID( "ModSession.TooManyEntries", "Mod pack '%#' holds %# files, more than %#", packPath.str(), reader.getFileCount(), settings._maxEntryCount );
            return false;
        }
        vector<string> listEntryPath;
        reader.collectAllEntryPaths( listEntryPath );
        const string packRoot  = ModManifest::makePackRoot( manifest._id );
        const string layerRoot = ModManifest::makeLayerRoot( manifest._id );
        // 팩 파일마다 밝힌 덮어쓰기 목록을, 밝힌 덮어쓰기 · 층마다 팩 파일 목록을 훑지 않는다(팩 파일 수 × 밝힌 수).
        unordered_set<string> uniqueEntryPath;
        for ( const string& entryPath : listEntryPath )
        {
            uniqueEntryPath.insert( entryPath );
        }
        unordered_set<string> uniqueOverride;
        for ( const string& overridePath : manifest._listOverride )
        {
            uniqueOverride.insert( overridePath );
        }
        unordered_set<string> uniqueLayer;
        for ( const string& layerPath : manifest._listLayer )
        {
            uniqueLayer.insert( layerPath );
        }
        uint64 unpackedBytes = 0; // 항목마다 상한 아래라 항목 수 상한(uint32) 안에서 합이 넘치지 않는다
        for ( const string& entryPath : listEntryPath )
        {
            // 층 폴더의 파일은 엔진 층이 기본 에셋에 얹으므로 밝힌 층만 둔다(정책을 지나지 않은 차이를 막는다).
            const string_view layerPath = AssetPaths::findUnderDomain( entryPath, layerRoot );
            if ( layerPath.empty() == false && ContainerUtil::contains( uniqueLayer, string( layerPath ) ) == false )
            {
                SW_LOG_ERROR_ID( "ModSession.UndeclaredLayer", "Mod pack '%#': '%#' is in the layer folder but '%#' is not a declared <Layer>", packPath.str(), entryPath, layerPath );
                return false;
            }
            PackReader::FileEntry entry;
            if ( reader.tryGetFileEntry( entryPath, entry ) == false || entry._uncompressedSize > settings._maxEntryBytes )
            {
                SW_LOG_ERROR_ID( "ModSession.EntryTooLarge", "Mod pack '%#': '%#' is unreadable or larger than %# bytes", packPath.str(), entryPath, settings._maxEntryBytes );
                return false;
            }
            unpackedBytes += entry._uncompressedSize;
            if ( unpackedBytes > settings._maxUnpackedBytes )
            {
                SW_LOG_ERROR_ID( "ModSession.PackUnpackedTooLarge", "Mod pack '%#' unpacks to more than %# bytes", packPath.str(), settings._maxUnpackedBytes );
                return false;
            }
            if ( AssetPaths::normalizeAssetID( entryPath ) != entryPath )
            {
                SW_LOG_ERROR_ID( "ModSession.BadEntryPath", "Mod pack '%#': '%#' is not an asset id in normal form (lowercase, '/', no '..')", packPath.str(), entryPath );
                return false;
            }
            const bool bIndexFile = entryPath == AssetPackIndex::kFileName || entryPath == MaterialTagIndex::kFileName; // 색인 둘은 훑기 뒤에 따로 본다
            const bool bDeclared  = AssetPaths::isUnderDomain( entryPath, packRoot ) || ContainerUtil::contains( uniqueOverride, entryPath );
            if ( bIndexFile == false && bDeclared == false )
            {
                SW_LOG_ERROR_ID( "ModSession.UndeclaredEntry", "Mod pack '%#': '%#' is neither under '%#/' nor a declared <Override>", packPath.str(), entryPath, packRoot );
                return false;
            }
            // 모드 팩은 바깥 사람이 쓴 입력이다 — 디코더가 블롭을 믿고 읽는 코덱(ACL)의 클립은 받지 않는다(`isCheckedCodecClip`).
            if ( StringUtil::endsWith( entryPath, AnimationClip::kExtension ) && ModSessionInternal::isCheckedCodecClip( reader, entryPath ) == false )
            {
                SW_LOG_ERROR_ID( "ModSession.ClipCodecRefused", "모드 팩 '%#': 애니메이션 클립 '%#' 을 읽지 못했거나 원본 코덱이 아니다 - 모드의 클립은 animationCodec=\"raw\" 로 임포트한다", packPath.str(), entryPath );
                return false;
            }
        }
        // 색인은 모든 항목이 크기 상한을 지난 뒤 한 번씩 읽는다. 머티리얼 색인 검사는 에셋 색인을 다시 읽지 않고 받는다.
        optional<AssetPackIndex> identity;
        if ( reader.hasFile( AssetPackIndex::kFileName ) )
        {
            identity = ModSessionInternal::readPackIndex<AssetPackIndex>( reader, AssetPackIndex::kFileName, packPath.str() );
            if ( identity.has_value() == false || ModSessionInternal::isModIndexOwnContent( *identity, packPath.str(), packRoot, uniqueEntryPath, outListClaimedGUID ) == false )
                return false;
        }
        if ( reader.hasFile( MaterialTagIndex::kFileName ) )
        {
            const optional<MaterialTagIndex> materialIndex = ModSessionInternal::readPackIndex<MaterialTagIndex>( reader, MaterialTagIndex::kFileName, packPath.str() );
            if ( materialIndex.has_value() == false ||
                 ModSessionInternal::isModMaterialIndexOwnContent( *materialIndex, identity, packPath.str(), packRoot, uniqueEntryPath, uniqueOverride ) == false )
                return false;
        }
        for ( const string& overridePath : manifest._listOverride )
        {
            if ( ContainerUtil::contains( uniqueEntryPath, overridePath ) == false )
            {
                SW_LOG_ERROR_ID( "ModSession.OverrideNotInPack", "Mod '%#' declares override '%#' but its pack does not hold it", manifest._id, overridePath );
                return false;
            }
            // 덮어쓸 기본 에셋이 있어야 한다 — 오타난 덮어쓰기는 아무것도 덮지 않고 새 파일만 남긴다.
            if ( AssetIO::hasAsset( AssetID{ overridePath } ) == false )
            {
                SW_LOG_ERROR_ID( "ModSession.OverrideTargetMissing", "Mod '%#' overrides '%#', which is not an asset of the game", manifest._id, overridePath );
                return false;
            }
        }
        for ( const string& layerPath : manifest._listLayer )
        {
            const string layerEntry = AssetComposition::makeLayerAssetID( layerRoot, layerPath );
            if ( ContainerUtil::contains( uniqueEntryPath, layerEntry ) == false )
            {
                SW_LOG_ERROR_ID( "ModSession.LayerNotInPack", "Mod '%#' declares layer '%#' but its pack does not hold '%#'", manifest._id, layerPath, layerEntry );
                return false;
            }
            // 층은 원본을 부모로 삼는다 — 원본이 없으면 얹을 곳이 없다(오타난 층이 조용히 아무것도 바꾸지 않게 두지 않는다).
            if ( AssetIO::hasAsset( AssetID{ layerPath } ) == false )
            {
                SW_LOG_ERROR_ID( "ModSession.LayerTargetMissing", "Mod '%#' layers '%#', which is not an asset of the game", manifest._id, layerPath );
                return false;
            }
        }
        return true;
    }

    bool ModSession::validateSaveCompatible( string_view savedText ) const
    {
        // 세이브 머리는 신뢰하지 않는 파일의 글이다 — 읽지 못하면 거절한다(구성을 짐작하지 않는다).
        ModSetDigest saved;
        if ( ModSetDigest::parseText( savedText, saved ) == false )
            return false;
        return _digest.validateSaveCompatible( saved );
    }
} // namespace sw
