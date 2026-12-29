#include "pch.h"

#include "Engine/Data/Content/AssetPaths.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildTarget.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "sw/config/ContentRoots.gen.h"
#include "sw/config/CookContract.gen.h"

#include "Foundation/AsyncFile/IContentFileSource.h"

namespace sw
{
    /**
     * @brief 객체 하나의 경로 상태 전부(경로 표 · 붙인 디스크 도메인 · 푼 경로 캐시)입니다 — 예전에는 이 파일의 프로세스 정적이었다.
     * @details 정적이던 때는 서비스가 서기 전(콘텐츠 루트 단계 · `setHostTarget` · `AssetManager::initialize`)과 엔진 없는 도구가 같은 한 벌을 나눠 썼고,
     *          캐시만 떼어 서비스로 보내면 한 상태가 두 주인으로 갈렸다. 이제 주인은 이 객체를 가진 쪽(`ContentRootSubsystem` · 도구) 하나다.
     */
    struct AssetPaths::State
    {
        /**
         * @brief 경로 표 하나(프로젝트 · 콘텐츠 루트, 검색 우선순위 · 검색 루트, 호스트가 읽지 않는 에셋 묶음)입니다. 만든 뒤 바꾸지 않는다.
         * @details 읽는 쪽(로더 · 디코드 워커 · 게임 스레드)은 지금 표를 원자 포인터로 한 번 잡아 잠금 없이 읽는다 — 쓰는 쪽이 칸을 제자리에서 고치던 때는 읽는 쪽이
         *          반쯤 고친 벡터를 볼 수 있었다. 쓰기는 사본을 고쳐 새 표로 갈아 끼운다(`AssetPathsInternal::publishTable`).
         */
        struct AssetPathTable
        {
            AbsolutePath          _contentRootFolderPath{}; ///< Content/ 최상위 루트(유일한 기준점)
            vector<string>        _listSearchPriority{};    ///< 검색 우선순위 토큰 목록
            vector<AbsolutePath>  _listAssetFolder{};       ///< findLooseFile 의 검색 루트 목록
            optional<BuildTarget> _excludingHostTarget{};   ///< 읽지 않는 에셋 묶음이 있는 호스트 대상(`isExcludedForTarget` 로 판정한다). 빼는 묶음이 없으면 비어 판정을 건너뛴다
            AbsolutePath          _cookedOverlayFolder{};   ///< 쿠킹 세션이 콘텐츠 루트 위에 덮는 쿠킹 폴더(`openCookSession`). 비면 덮지 않는다
        };

        /**
         * @brief 푼 경로 캐시의 한 칸입니다. `_path` 가 비면 "디스크에 없다" 를 기억한 칸(음성 결과)입니다.
         * @details 없는 파일은 나중에 생길 수 있으므로 음성 칸은 기억한 때의 `FileUtil::getCreationEpoch` 가 지금과 같은 동안만 믿는다. 있는 파일은 나중에 지워질 수 있으므로
         *          양성 칸은 기억한 때의 `FileUtil::getRemovalEpoch` 가 지금과 같은 동안만 믿는다(`_epoch` 는 칸의 종류에 맞는 쪽 값이다). 이 프로세스가 파일을 만들면(지우면)
         *          에포크가 올라 모든 음성(양성) 칸이 한꺼번에 낡는다. 검색 목록이 바뀔 때(`clearPathCache`)는 모든 칸을 버린다.
         */
        struct ResolvedEntry
        {
            AbsolutePath _path{};
            uint64       _epoch{ 0 };
        };

        /**
         * @brief 해석을 시작한 때의 세대입니다. 저장은 이 값을 들고서만 할 수 있습니다(`storeResolved`) — 해석하는 동안 검색 목록이 바뀌었으면(`clearPathCache`) 옛 목록으로 푼
         *        결과를 새 캐시에 넣지 않는다. 찾기 전에 한 번 잡고(`captureGeneration`) 찾은 뒤 저장에 넘긴다.
         */
        struct PathCacheGeneration
        {
            uint64 _layoutGeneration{ 0 };
            uint64 _creationEpoch{ 0 };
            uint64 _removalEpoch{ 0 };
        };

        /** @brief `mountDiskDomain` 으로 붙인 도메인 하나입니다. */
        struct MountedDiskDomain
        {
            string       _domain; ///< 소문자 도메인 이름(`/` 없음)
            AbsolutePath _folder; ///< 디스크 폴더(끝 `/` 없음)
        };

        /** @brief 에셋 id 하나가 가리키는 디스크 자리입니다 — 도메인 루트 폴더와 그 아래 키(빈 키는 도메인 루트 자신). */
        struct DomainLocation
        {
            AbsolutePath _root;
            string       _key;

            /** @brief 가리키는 디스크 경로입니다. */
            AbsolutePath makePath() const { return _root.join( _key ); }
        };

        // --- 푼 경로 캐시 ---
        mutex                                                 _cacheMutex{};
        uint64 _layoutGeneration                              SW_GUARDED_BY( _cacheMutex ){ 0 }; ///< 검색 목록 · 루트 · 마운트가 바뀔 때마다 오른다(`clearPathCache`)
        unordered_map<string, ResolvedEntry> _mapResolvedPath SW_GUARDED_BY( _cacheMutex ){};
        uint32 _missingEntryCount                             SW_GUARDED_BY( _cacheMutex ){ 0 }; ///< 캐시의 "없음" 칸 수(`kMaxMissingEntries` 까지만 쌓는다)

        // --- 경로 표 ---
        /**
         * @brief 지금 경로 표와 지난 표들입니다. 지난 표는 놓지 않는다 — 읽는 쪽이 잡은 표의 참조(`getRootFolderPath` 의 `const string&` 따위)가 이 객체가 사는 동안 유효해야 한다.
         * @details 표는 기동 · 설정 로드 · 호스트 타깃 때만 새로 생겨 몇 개뿐이다.
         */
        AssetPathTable                                         _initialTable{};
        atomic<const AssetPathTable*>                          _pCurrentTable{ &_initialTable };
        mutex                                                  _publishMutex{};
        vector<unique_ptr<AssetPathTable>> _listPublishedTable SW_GUARDED_BY( _publishMutex ){};
        bool                                                   _bInitialized{ SW_FALSE }; ///< `initialize()` 가 성공했는지(소유자가 직렬 구간에서만 쓴다)

        // --- 붙인 디스크 도메인 ---
        mutex                                     _diskDomainMutex{};
        vector<MountedDiskDomain> _listDiskDomain SW_GUARDED_BY( _diskDomainMutex ){};
        atomic<uint64>                            _diskDomainGeneration{ 0 }; ///< 붙이고 뗄 때마다 오른다(`getDiskDomainGeneration`)
        atomic<uint32>                            _diskDomainCount{ 0 };      ///< `_listDiskDomain` 의 크기. 0 이면 id 정규화 · 잠금 없이 "없음" 이다
        DiskDomainUnmountedEvent                  _onDiskDomainUnmounted{};   ///< 떼기 알림(`unmountDiskDomain` 이 잠금 밖에서 부른다)

        // --- 콘텐츠 소스 ---
        DiskContentFileSource                  _diskFileSource{}; ///< 데스크톱의 기본 소스
        ObserverSlot<const IContentFileSource> _fileSourceSlot{}; ///< 건 소스(`setFileSource`). 읽기 스레드가 잠금 없이 읽는다

        // --- 쿠킹 세션 ---
        atomic<int32> _cookSessionDepth{ 0 }; ///< 열린 `CookSession` 수(`openCookSession`)

        // --- 읽기 문맥 ---
        atomic<uint64>                                         _readContextRevision{ 0 }; ///< 같은 id 가 다른 결과로 읽히게 바뀐 횟수(`markReadContextChanged`)
        mutex                                                  _readContextMutex{};
        unordered_map<string, uint64> _mapChangedKeyToRevision SW_GUARDED_BY( _readContextMutex ){}; ///< 문맥 키 → 마지막으로 바뀐 번호

        // --- 쓰기 정책 ---
        FileWritePolicy::RuleSubscription         _createRuleSubscription{};   ///< 콘텐츠 트리의 새 이름은 소문자(`initialize` 가 건다, 이 객체와 함께 걷힌다)
        FileWritePolicy::CheckoutRuleSubscription _checkoutRuleSubscription{}; ///< 콘텐츠 트리의 읽기 전용은 체크아웃하지 않은 파일(`initialize` 가 건다)
    };

    namespace
    {
        /** @brief 콘텐츠 배치 표(생성 헤더 `ContentRoots.gen.h` — `ContentFolders.json`)와, 에셋 id ↔ 콘텐츠 뿌리 기준 경로를 바꾸는 규칙입니다. 파이썬 짝은 `Scripts/common/content_layout.py` 의 `ContentLayout` 이다. */
        struct AssetPathsInternal
        {
            using State               = AssetPaths::State;
            using AssetPathTable      = State::AssetPathTable;
            using PathCacheGeneration = State::PathCacheGeneration;
            using MountedDiskDomain   = State::MountedDiskDomain;
            using DomainLocation      = State::DomainLocation;

            struct TypeRow
            {
                ContentRootType _type;
                string_view     _folder; ///< 도메인 폴더 아래 폴더 한 마디
                string_view     _prefix; ///< id 앞에 붙는 마디(사람이 적는 종류는 빈 글)
            };

            struct DomainRow
            {
                string_view _name;   ///< id 의 도메인 마디
                string_view _folder; ///< 콘텐츠 뿌리 아래 폴더(`engine` · `game/hub`)
            };

            struct RoleRow
            {
                AssetDomainRole _role;
                string_view     _name; ///< 도메인 이름(소문자, 마디는 `/`)
            };

            /** @brief 에셋 id 하나를 가른 것입니다. 글은 모두 받은 id 의 조각이다. */
            struct IDParts
            {
                ContentRootType  _type{ ContentRootType::Authored };
                bool             _bDevelopment{ SW_FALSE }; ///< `dev/…` 이거나 그 원본(`raw/dev/…`)인지
                const DomainRow* _pDomainRow{ nullptr };    ///< 표의 도메인. DLC 면 nullptr
                string_view      _dlcName{};                ///< DLC 이름. 표의 도메인이면 빈 글
                string_view      _domain{};                 ///< 앞 마디까지 붙은 도메인(`dev/engine`)
                string_view      _relative{};               ///< 도메인 아래(도메인 자신이면 빈 글)
            };

#define SW_CONTENT_TYPE_ROW( type, folder, prefix ) TypeRow{ ContentRootType::type, folder, prefix },
            static constexpr TypeRow kArrTypeRow[] = { SW_CONTENT_TYPE_TABLE( SW_CONTENT_TYPE_ROW ) };
#undef SW_CONTENT_TYPE_ROW

#define SW_CONTENT_DOMAIN_ROW( name, folder ) DomainRow{ name, folder },
            static constexpr DomainRow kArrDomainRow[] = { SW_CONTENT_DOMAIN_TABLE( SW_CONTENT_DOMAIN_ROW ) };
#undef SW_CONTENT_DOMAIN_ROW

#define SW_ASSET_DOMAIN_ROLE_ROW( role, name ) RoleRow{ AssetDomainRole::role, name },
            static constexpr RoleRow kArrRoleRow[] = { SW_ASSET_DOMAIN_ROLE_TABLE( SW_ASSET_DOMAIN_ROLE_ROW ) };
#undef SW_ASSET_DOMAIN_ROLE_ROW

            static constexpr const TypeRow& getTypeRow( ContentRootType type )
            { return kArrTypeRow[static_cast<size_t>( type )]; }

            static constexpr bool isOrderedByType()
            { return SW_COUNT_OF( kArrTypeRow ) == kEnumCount<ContentRootType> && EnumTableUtil::isEnumKeyedTableOrdered( kArrTypeRow, &TypeRow::_type ); }
            static constexpr bool isOrderedByRole()
            { return SW_COUNT_OF( kArrRoleRow ) == kEnumCount<AssetDomainRole> && EnumTableUtil::isEnumKeyedTableOrdered( kArrRoleRow, &RoleRow::_role ); }

            /** @brief @p rest 의 첫 마디를 떼어 돌려줍니다. 마지막 마디였으면 @p rest 는 빈 글이 됩니다. */
            static string_view popComponent( string_view& rest )
            {
                const size_t      separator = rest.find_first_of( PathRules::kSeparators );
                const string_view head      = rest.substr( 0, separator );
                rest                        = separator == string_view::npos ? string_view{} : rest.substr( separator + 1 );
                return head;
            }

            /** @brief @p rest 가 폴더 @p folder(마디 여럿일 수 있다) 자신이거나 그 아래면 그만큼 떼고 true 입니다. 대소문자는 디스크 규칙입니다. */
            [[nodiscard]] static bool tryStripFolder( string_view& rest, string_view folder )
            {
                const bool bAtBoundary = rest.size() == folder.size() || ( rest.size() > folder.size() && CharUtil::isPathSeparator( rest[folder.size()] ) );
                if ( bAtBoundary == false || PathRules::isSameFoldedDiskText( rest.substr( 0, folder.size() ), folder ) == false )
                    return false;
                rest = rest.size() == folder.size() ? string_view{} : rest.substr( folder.size() + 1 );
                return true;
            }

            /** @brief id 의 마디 @p component 가 표의 마디 @p name(빈 글이면 맞지 않는다)인지입니다. */
            static bool isMark( string_view component, string_view name )
            { return name.empty() == false && StringUtil::equals( component, name, TextCase::IgnoreCase ); }

            static const DomainRow* findDomainRow( string_view name )
            {
                for ( const DomainRow& row : kArrDomainRow )
                {
                    if ( isMark( name, row._name ) )
                        return &row;
                }
                return nullptr;
            }

            /** @brief @p domain 앞의 개발 전용 마디(`dev/`)를 뗀 이름입니다. 없으면 그대로입니다. */
            static string_view stripDevelopmentPrefix( string_view domain )
            {
                const string_view under = AssetPaths::findUnderDomain( domain, getTypeRow( ContentRootType::Development )._prefix );
                return under.empty() ? domain : under;
            }

            /** @brief @p assetID 를 가릅니다. 콘텐츠 도메인이 아니면(도메인 없는 키 · 역할 도메인 · `dev` 뿐인 글) 없음입니다. */
            [[nodiscard]] static optional<IDParts> splitAssetID( string_view assetID )
            {
                IDParts     parts;
                string_view rest = assetID;
                string_view last = popComponent( rest );
                if ( isMark( last, getTypeRow( ContentRootType::Source )._prefix ) )
                {
                    parts._type = ContentRootType::Source;
                    last        = popComponent( rest );
                }
                if ( isMark( last, getTypeRow( ContentRootType::Development )._prefix ) )
                {
                    parts._type         = parts._type == ContentRootType::Source ? ContentRootType::Source : ContentRootType::Development;
                    parts._bDevelopment = SW_TRUE;
                    last                = popComponent( rest );
                }
                if ( isMark( last, SW_CONTENT_DLC_DOMAIN ) )
                {
                    last           = popComponent( rest );
                    parts._dlcName = last;
                }
                else
                {
                    parts._pDomainRow = findDomainRow( last );
                }
                if ( parts._pDomainRow == nullptr && parts._dlcName.empty() )
                    return nullopt;
                parts._domain   = assetID.substr( 0, static_cast<size_t>( last.data() + last.size() - assetID.data() ) );
                parts._relative = rest;
                return parts;
            }

            /** @brief 가른 id 의 종류 폴더입니다(콘텐츠 뿌리 기준 — `engine/resource` · `game/hub/dlc/<이름>/raw/dev`). */
            static string makeTypeFolder( const IDParts& parts )
            {
                const string domainFolder = parts._pDomainRow != nullptr ? string( parts._pDomainRow->_folder ) : PathUtil::joinPath( SW_CONTENT_DLC_FOLDER, StringUtil::toLower( parts._dlcName ) );
                const string typeFolder   = PathUtil::joinPath( domainFolder, getTypeRow( parts._type )._folder );
                const bool   bSourceOfDev = parts._type == ContentRootType::Source && parts._bDevelopment;
                return bSourceOfDev ? PathUtil::joinPath( typeFolder, getTypeRow( ContentRootType::Development )._prefix ) : typeFolder;
            }

            /** @brief 콘텐츠 뿌리 기준 경로 @p relative 의 에셋 id 입니다(`splitAssetID` · `makeTypeFolder` 의 짝). 종류 폴더 밖이면 빈 글입니다. */
            static string makeAssetID( string_view relative )
            {
                string_view rest = relative;
                string      domain;
                if ( tryStripFolder( rest, SW_CONTENT_DLC_FOLDER ) ) // 게임 폴더 안이라 도메인 표보다 먼저 본다
                {
                    const string_view name = popComponent( rest );
                    if ( name.empty() )
                        return {};
                    domain = PathUtil::joinPath( SW_CONTENT_DLC_DOMAIN, name );
                }
                else
                {
                    const DomainRow* const pRow = VectorUtil::findIf( kArrDomainRow, [&rest]( const DomainRow& row )
                    { return tryStripFolder( rest, row._folder ); } );
                    if ( pRow == nullptr )
                        return {};
                    domain = pRow->_name;
                }
                const string_view    typeFolder = popComponent( rest );
                const TypeRow* const pType      = VectorUtil::findIf( kArrTypeRow, [typeFolder]( const TypeRow& row )
                { return PathRules::isSameFoldedDiskText( typeFolder, row._folder ); } );
                if ( pType == nullptr )
                    return {};
                const string_view developmentPrefix = getTypeRow( ContentRootType::Development )._prefix;
                if ( pType->_type == ContentRootType::Source && tryStripFolder( rest, developmentPrefix ) )
                    domain = PathUtil::joinPath( developmentPrefix, domain );
                const string id = pType->_prefix.empty() ? domain : PathUtil::joinPath( pType->_prefix, domain );
                return rest.empty() ? id : PathUtil::normalizeSeparators( PathUtil::joinPath( id, rest ) );
            }

            /** @brief 콘텐츠 뿌리 @p contentRoot 의 디스크에 있는 DLC 이름입니다(이름 차례 — `FileUtil::collectFolders` 의 차례). */
            static vector<string> collectDLCNames( const AbsolutePath& contentRoot )
            {
                vector<string> listName;
                if ( contentRoot.empty() )
                    return listName;
                vector<AbsolutePath> listFolder;
                (void)FileUtil::collectFolders( contentRoot.join( SW_CONTENT_DLC_FOLDER ), listFolder, ScanDepth::TopOnly ); // DLC 폴더가 없으면 DLC 가 없는 게임이다
                for ( const AbsolutePath& folder : listFolder )
                {
                    listName.emplace_back( PathUtil::getFileNamePart( folder.str() ) );
                }
                return listName;
            }

            /** @brief 경로 캐시의 할당 태그입니다 — 캐시는 에셋 색인의 몫이라 부르는 쪽(스플래시 · 모듈 · 워커)의 태그가 아니다(재해시가 어디서 일어나든). */
            static constexpr MemoryTag kCacheMemoryTag = MemoryTag::Asset;

            /** @brief "없음" 칸의 상한입니다. 없는 이름은 바깥 글(모드 · 콘솔 · 데이터 오타)이 끝없이 만들 수 있다. 넘으면 기억하지 않고 매번 훑는다. */
            static constexpr uint32 kMaxMissingEntries = 4096;

            /** @brief 지금 경로 표입니다. 한 번 잡아 그 안에서 읽는다(칸마다 다시 잡으면 둘 사이에 표가 바뀔 수 있다). */
            static const AssetPathTable& getTable( const State& state ) { return *state._pCurrentTable.load( std::memory_order_acquire ); }

            /**
             * @brief 지금 표의 사본을 @p edit 로 고쳐 새 표로 갈아 끼웁니다. 쓰는 API(직렬 구간)만 부른다. @p edit 안에서 다시 갈아 끼우지 않는다.
             * @return 새 표입니다.
             */
            template <typename TEdit>
            static const AssetPathTable& publishTable( State& state, TEdit&& edit )
            {
                ScopedLock<mutex>          lock( state._publishMutex );
                unique_ptr<AssetPathTable> next = make_unique<AssetPathTable>( getTable( state ) );
                edit( *next );
                // 같은 내용의 표가 이미 있으면 그것으로 되돌린다 — 같은 설정을 다시 넣을 때 표가 쌓이지 않게. 지난 표를 놓지 않는 대신 늘어나는 것은
                // 서로 다른 내용뿐이다. 놓는 훅은 두지 않는다 — 읽는 쪽이 쥔 참조를 끊는 길이 된다.
                const AssetPathTable* pNext = isSameTable( state._initialTable, *next ) ? &state._initialTable : nullptr;
                for ( size_t index = 0; pNext == nullptr && index < state._listPublishedTable.size(); ++index )
                {
                    if ( isSameTable( *state._listPublishedTable[index], *next ) )
                        pNext = state._listPublishedTable[index].get();
                }
                if ( pNext == nullptr )
                {
                    pNext = next.get();
                    state._listPublishedTable.push_back( std::move( next ) );
                }
                state._pCurrentTable.store( pNext, std::memory_order_release );
                return *pNext;
            }

            /** @brief 두 표의 내용이 같으면 true 입니다(`publishTable` 이 같은 표를 다시 쓴다). */
            static bool isSameTable( const AssetPathTable& left, const AssetPathTable& right )
            {
                return left._contentRootFolderPath == right._contentRootFolderPath &&
                       left._listSearchPriority == right._listSearchPriority && left._listAssetFolder == right._listAssetFolder &&
                       left._excludingHostTarget == right._excludingHostTarget && left._cookedOverlayFolder == right._cookedOverlayFolder;
            }

            /**
             * @brief 콘텐츠 도메인 루트 @p root 의 키 @p key 를 쿠킹 폴더의 같은 에셋 id 자리에서 찾습니다. 덮는 층이 없거나 @p root 가 콘텐츠 뿌리 밖(붙인 도메인 · 작업 도메인)이거나
             *        그 자리에 파일이 없으면 빈 경로입니다. 폴더는 덮지 않는다(쿠킹 폴더에도 같은 이름의 폴더가 생겨 폴더 id 가 산출물 쪽으로 풀린다).
             * @details 찾는 차례는 쿠킹 폴더 → 콘텐츠 루트다. 언리얼 pak 마운트 우선순위(패치 pak 이 같은 경로를 덮는다)와 같고, 유니티 Library 처럼 산출물을 원본과 다른 폴더에 둔다.
             */
            static AbsolutePath findInCookedOverlay( const AssetPathTable& table, const AbsolutePath& root, string_view key )
            {
                const bool bHasOverlay = table._cookedOverlayFolder.empty() == false && table._contentRootFolderPath.empty() == false;
                if ( bHasOverlay == false )
                    return {};
                const string assetID = AssetPaths::toContentAssetID( table._contentRootFolderPath, root.join( key ).str() );
                if ( assetID.empty() || AssetPaths::isScratchAssetID( assetID ) )
                    return {};
                const AbsolutePath cooked = table._cookedOverlayFolder.join( assetID );
                return FileUtil::exists( cooked ) && FileUtil::isFolder( cooked ) == false ? cooked : AbsolutePath{};
            }

            /** @brief @p root 아래 도메인의 디스크 폴더입니다. 없으면 빈 경로입니다(새 표를 짓는 동안 그 표의 루트로 푼다). */
            static AbsolutePath findDomainFolderUnder( const AbsolutePath& root, string_view domainName )
            {
                if ( root.empty() || domainName.empty() )
                    return {};
                AbsolutePath domainDir = AssetPaths::joinContentPath( root, domainName );
                return FileUtil::isFolder( domainDir ) ? domainDir : AbsolutePath{};
            }

            /** @brief @p root 와 우선순위 @p listPriority 로 검색 루트 목록을 짓습니다(디스크를 본다 — 잠금 밖에서 부른다). 도메인을 이름으로 풀고 `dlc` · `dev/dlc` 는 디스크의 DLC 전부로 펼친다. */
            static vector<AbsolutePath> makeAssetFolders( const AbsolutePath& root, const vector<string>& listPriority )
            {
                using Layout = AssetPathsInternal;
                vector<AbsolutePath> listFolder;
                if ( root.empty() )
                    return listFolder;
                const vector<string> listDLC = Layout::collectDLCNames( root );
                listFolder.reserve( listPriority.size() + listDLC.size() );
                // 순서는 우선순위 그대로 두고 같은 폴더는 한 번만 넣는다.
                const auto addDomain = [&root, &listFolder]( string_view domain )
                {
                    const AbsolutePath domainDir = findDomainFolderUnder( root, domain );
                    if ( domainDir.empty() == false )
                        VectorUtil::addUnique( listFolder, domainDir );
                };
                for ( const string& tokenRaw : listPriority )
                {
                    const string token = PathUtil::normalizePath( tokenRaw ).str();
                    if ( Layout::isMark( Layout::stripDevelopmentPrefix( token ), SW_CONTENT_DLC_DOMAIN ) == false )
                    {
                        addDomain( token );
                        continue;
                    }
                    for ( const string& name : listDLC )
                    {
                        addDomain( PathUtil::joinPath( token, name ) );
                    }
                }
                return listFolder;
            }

            /** @brief 칸이 믿을 만한지 가르는 에포크입니다. 음성 칸(@p path 가 빔)은 만든 횟수, 양성 칸은 지운 횟수입니다. */
            static uint64 selectEpoch( const AbsolutePath& path, uint64 creationEpoch, uint64 removalEpoch ) { return path.empty() ? creationEpoch : removalEpoch; }

            /** @brief 푼 경로 캐시의 계측 칸입니다(`AssetPath`: 적중 = 캐시가 답함, 실패 = 디스크를 훑음). 계측 레지스트리의 손잡이라 객체 상태가 아니다. */
            static const CacheStatsHandle& getPathStats()
            {
                static const CacheStatsHandle s_stats = CacheStats::getOrCreate( "AssetPath" );
                return s_stats;
            }
            /** @brief 음성 결과의 계측 칸입니다(`AssetPathMissing`: 적중 = 기억한 "없음" 으로 답함, 실패 = 디스크를 훑었더니 없었음). 실패가 많고 적중이 적으면 음성 캐시가 헛돈다. */
            static const CacheStatsHandle& getMissingStats()
            {
                static const CacheStatsHandle s_stats = CacheStats::getOrCreate( "AssetPathMissing" );
                return s_stats;
            }

            /** @brief 해석을 시작하는 지금의 세대를 잡습니다. 찾기 전에 한 번 잡는다. */
            static PathCacheGeneration captureGeneration( State& state )
            {
                ScopedLock<mutex> lock( state._cacheMutex );
                return PathCacheGeneration{ state._layoutGeneration, FileUtil::getCreationEpoch(), FileUtil::getRemovalEpoch() };
            }

            /** @brief 캐시에서 찾습니다. 찾았으면 true 이고 @p outPath 가 비면 "없음" 입니다. 기억한 뒤 파일이 만들어졌거나(음성 칸) 지워진(양성 칸) 낡은 칸은 없는 것으로 칩니다. */
            [[nodiscard]] static bool tryGetResolved( State& state, const string& cacheKey, AbsolutePath& outPath )
            {
                const uint64      creationEpoch = FileUtil::getCreationEpoch();
                const uint64      removalEpoch  = FileUtil::getRemovalEpoch();
                ScopedLock<mutex> lock( state._cacheMutex );
                const auto        it = state._mapResolvedPath.find( cacheKey );
                if ( it == state._mapResolvedPath.end() )
                    return false;
                if ( it->second._epoch != selectEpoch( it->second._path, creationEpoch, removalEpoch ) )
                    return false; // 기억한 뒤 파일이 만들어지거나 지워졌다 — 다시 훑는다
                outPath = it->second._path;
                return true;
            }

            /** @brief 푼 결과(@p path 가 비면 "없음")를 저장합니다. @p generation 의 검색 목록 세대가 이미 낡았으면 저장하지 않습니다. */
            static void storeResolved( State& state, string&& cacheKey, const AbsolutePath& path, const PathCacheGeneration& generation )
            {
                const ScopedMemoryTag   memoryScope{ kCacheMemoryTag };
                const CacheStatsHandle& stats = getPathStats(); // 처음 부르면 로그를 쓸 수 있다 — 잠그기 전에 받는다
                ScopedLock<mutex>       lock( state._cacheMutex );
                if ( generation._layoutGeneration != state._layoutGeneration )
                    return;
                const bool bMissing = path.empty();
                auto       it       = state._mapResolvedPath.find( cacheKey );
                if ( it == state._mapResolvedPath.end() )
                {
                    if ( bMissing && state._missingEntryCount >= kMaxMissingEntries )
                        return;
                    it = state._mapResolvedPath.try_emplace( std::move( cacheKey ) ).first;
                    stats.addItemCount( 1 );
                }
                else if ( it->second._path.empty() )
                {
                    --state._missingEntryCount;
                }
                it->second._path  = path;
                it->second._epoch = selectEpoch( path, generation._creationEpoch, generation._removalEpoch );
                if ( bMissing )
                    ++state._missingEntryCount;
            }

            /**
             * @brief 이 플랫폼의 파일 시스템이 대소문자를 구분하는지입니다. POSIX 쪽은 구분합니다 — Windows 는 소문자로 이어도 같은 폴더라 새 경로를 디스크 표기에 맞출 일이 없습니다.
             * @details `findLooseFile` 의 `SW_PLATFORM_POSIX` 재시도와 같은 기준입니다. `toDiskPath` 는 이 값으로 분기해 Windows 에서도 같은 코드가 컴파일됩니다.
             */
#if defined( SW_PLATFORM_POSIX )
            static constexpr bool kCaseSensitiveFileSystem = true;
#elif defined( SW_PLATFORM_WINDOWS )
            static constexpr bool kCaseSensitiveFileSystem = false;
#else
    #error "Unsupported platform"
#endif

            /** @brief 소문자 id 의 첫 성분이 붙인 도메인이면 그 폴더와 나머지 키입니다. */
            [[nodiscard]] static optional<DomainLocation> findMountedDiskDomain( State& state, string_view lowerRel )
            {
                // 도메인 이름만인 id(`testproject`)는 그 폴더 자신이다 — 콘텐츠 트리의 도메인(`engine` · `game`)이 빈 키로 뿌리를 가리키는 것과 같다.
                const size_t firstSlash    = lowerRel.find( '/' );
                const bool   bNoDiskDomain = state._diskDomainCount.load( std::memory_order_acquire ) == 0;
                const bool   bNoDomainPart = firstSlash == 0 || lowerRel.empty();
                if ( bNoDiskDomain || bNoDomainPart )
                    return nullopt;
                const string_view domain = lowerRel.substr( 0, firstSlash );
                const string      key    = firstSlash == string_view::npos ? string{} : string( lowerRel.substr( firstSlash + 1 ) );
                ScopedLock<mutex> lock{ state._diskDomainMutex };
                for ( const MountedDiskDomain& mounted : state._listDiskDomain )
                {
                    if ( mounted._domain == domain )
                        return DomainLocation{ mounted._folder, key };
                }
                return nullopt;
            }

            /** @brief 절대 경로 @p absolutePath 가 붙인 디스크 도메인 폴더 아래면 그 도메인의 id(`<도메인>/<폴더 아래 경로>`)를 적고 true 입니다. */
            [[nodiscard]] static bool tryGetDiskDomainID( State& state, const DiskPath& absolutePath, string& outID )
            {
                ScopedLock<mutex> lock{ state._diskDomainMutex };
                for ( const MountedDiskDomain& mounted : state._listDiskDomain )
                {
                    string relative;
                    if ( PathUtil::tryMakePathUnderRoot( mounted._folder.str(), absolutePath.str(), relative ) == false ) // 대소문자는 OS 규칙
                        continue;
                    outID = AssetPaths::makeAssetID( mounted._domain, relative );
                    return true;
                }
                return false;
            }

            /**
             * @brief 에셋 id 글에 `:` · NUL 이 있으면 true 입니다(`normalizeAssetID` · `findLooseFile` · `collectLooseFolders` 의 입구 검사).
             * @details `:` 는 Windows 에서 대체 데이터 스트림 · 드라이브 상대 경로로 풀리고, NUL 은 OS 호출에서 글을 자른다. id 는 모드 · 서버 글에서도 오므로 디스크에 닿기 전에 막는다.
             */
            [[nodiscard]] static bool hasForbiddenIDChar( string_view text ) { return text.find( ':' ) != string_view::npos || text.find( '\0' ) != string_view::npos; }

            /**
             * @brief 락 없이 읽는 표(검색 목록 · 루트 · 호스트 제외 그룹)를 갈아 끼우는 API 가 병렬 단계 중에 불리지 않았는지 단언합니다.
             * @details 쓰기는 메인 스레드의 직렬 구간(기동 · 설정 로드 · 에디터 모드 전환)에서만 한다. `initialize()` 의 첫 호출은 소유자의 기동(직렬)이라 대상이 아니다.
             * @param pAPIName 로그에 남길 API 이름
             */
            static void assertSerialPhase( const utf8* pAPIName )
            {
                SW_LOG_ASSERT( TaskSubsystem::isInParallelBody() == false && TaskSubsystem::isOnPoolWorkerThread() == false,
                               "AssetPaths::%# swaps the lock-free path table and must run in a serial phase (not on a worker or inside a parallel body)", pAPIName );
            }

            /**
             * @brief 전역 ID(붙인 디스크 도메인 · 작업 도메인 · `engine/…` · `dev/game/…` 같은 콘텐츠 도메인)를 도메인 루트로 매핑합니다.
             * @param lowerRel normalizePath 한 상대 키
             * @return 알려진 전역 ID 이고 그 루트가 있으면 도메인 루트와 그 아래 키입니다(도메인 이름만 있으면 빈 키).
             */
            [[nodiscard]] static optional<DomainLocation> mapGlobalIDToRoot( State& state, string_view lowerRel )
            {
                // 0. 붙인 디스크 도메인(`mountDiskDomain`)은 콘텐츠 루트와 무관하게 그 폴더로 푼다.
                const bool bAssetID = lowerRel.empty() == false && PathUtil::isAbsolutePath( lowerRel ) == false;
                if ( bAssetID )
                {
                    optional<DomainLocation> mounted = findMountedDiskDomain( state, lowerRel );
                    if ( mounted.has_value() )
                        return mounted;
                }
                // 에셋 id 구간 판정은 접은 키 형식으로 한다(`PathKey` — 이미 접은 글이라 다시 접어도 같다).
                const PathKey key = PathUtil::normalizePath( lowerRel );
                // 작업 도메인은 실행 뿌리 아래다(`getScratchFolderPath`) — 처음 쓸 때 생기는 폴더라 아직 없어도 도메인이다(빈 트리의 첫 쓰기가 상대 키로 거절되지 않게).
                const string_view scratchDomain = AssetPaths::getDomainName( AssetDomainRole::Scratch );
                if ( bAssetID && key.isAtOrUnderComponent( scratchDomain ) )
                    return DomainLocation{ AssetPaths::getScratchFolderPath(), key.getSuffixAfterComponent( scratchDomain ) };

                const AbsolutePath&                         contentRoot = getTable( state )._contentRootFolderPath; // 표는 놓지 않으므로 참조가 유효하다
                const optional<AssetPathsInternal::IDParts> parts       = AssetPathsInternal::splitAssetID( lowerRel );
                if ( contentRoot.empty() || parts.has_value() == false )
                    return nullopt;
                // 도메인 이름만이면(`engine`) 그 도메인 루트다(빈 키).
                DomainLocation location{ contentRoot.join( AssetPathsInternal::makeTypeFolder( *parts ) ), string( parts->_relative ) };
                return FileUtil::isFolder( location._root ) ? optional<DomainLocation>{ std::move( location ) } : nullopt;
            }

            /**
             * @brief 검색 · 도메인 루트 하나 아래에 파일이 있으면 절대 경로를 반환합니다.
             * @param root 절대 루트
             * @param relFile 루트 아래 상대 파일
             * @return 있으면 그 경로, 없으면 빈 경로
             */
            static AbsolutePath findUnderRoot( const AbsolutePath& root, string_view relFile )
            {
                if ( root.empty() )
                    return {};
                // 빈 키는 도메인 루트 자신이다(`game` 처럼 도메인 폴더를 가리키는 id — `mapGlobalIDToRoot` 가 빈 키로 돌려준다).
                AbsolutePath absolutePath = root.join( relFile );
                return FileUtil::exists( absolutePath ) ? absolutePath : AbsolutePath{};
            }

            /**
             * @brief 검색 루트 목록을 돌며 findUnderRoot 를 부릅니다.
             * @param listRoot findLooseFile 검색 루트들
             * @param relFile 상대 파일 키
             * @return 처음 찾은 절대 경로입니다. 없으면 빈 경로입니다.
             */
            static AbsolutePath findAmongRoots( const vector<AbsolutePath>& listRoot, string_view relFile )
            {
                for ( const AbsolutePath& root : listRoot )
                {
                    AbsolutePath hit = findUnderRoot( root, relFile );
                    if ( hit.empty() == false )
                        return hit;
                }
                return {};
            }

            /**
             * @brief 캐시를 보지 않고 @p assetID(접은 글 @p lowerFile)를 디스크에서 풉니다. @p bCookedOverlay 면 콘텐츠 루트 자리마다 쿠킹 폴더를 먼저 본다.
             * @return 찾은 경로입니다. 없으면 빈 경로입니다.
             */
            static AbsolutePath resolveLoose( State& state, [[maybe_unused]] string_view assetID, const string& lowerFile, bool bCookedOverlay )
            {
                const AssetPathTable&          table = getTable( state ); // 표 하나를 잡아 그 안에서 읽는다
                AbsolutePath                   found;
                const optional<DomainLocation> location = mapGlobalIDToRoot( state, lowerFile );
                if ( location.has_value() )
                {
                    found = bCookedOverlay ? findInCookedOverlay( table, location->_root, location->_key ) : AbsolutePath{};
                    if ( found.empty() )
                        found = findUnderRoot( location->_root, location->_key );
#if defined( SW_PLATFORM_POSIX )
                    // 대소문자를 가리는 파일시스템: 소문자 키로 못 찾았으면 원래 표기로 다시 찾는다. 키는 접은 글의 끝 조각이라 같은 길이로 원문에서 뗀다 —
                    // 붙인 디스크 도메인은 `scratch/raw` 처럼 `/` 를 담을 수 있어 첫 `/` 뒤를 키로 볼 수 없다. 접기가 글 길이를 바꿨으면(`./` 를 뗐다) 원문 표기를 맞출 수 없어 다시 찾지 않는다.
                    const string raw       = PathUtil::normalizeSeparators( assetID );
                    const bool   bRetryRaw = found.empty() && lowerFile != assetID && raw.size() == lowerFile.size();
                    if ( bRetryRaw )
                    {
                        const string rawKey = raw.substr( raw.size() - location->_key.size() );
                        found               = rejectUppercaseContentFile( assetID, findUnderRoot( location->_root, rawKey ) );
                    }
                    // 붙인 디스크 도메인의 폴더는 대소문자가 섞일 수 있고, 기록해 둔 id(쿠킹 입력 등)는 소문자뿐이라 원래 표기가 없다 — 폴더를 훑어 소문자가 같은 항목으로 푼다.
                    // 콘텐츠 트리의 도메인은 소문자 규칙이라 훑지 않는다(없는 파일을 묻는 호출이 훑기를 부르지 않게).
                    if ( found.empty() )
                    {
                        const optional<DomainLocation> mounted = findMountedDiskDomain( state, lowerFile );
                        if ( mounted.has_value() )
                        {
                            const AbsolutePath hit = FileUtil::findPathIgnoringCase( mounted->_root, mounted->_key );
                            if ( hit.empty() == false && FileUtil::exists( hit ) )
                                found = hit;
                        }
                    }
#endif
                    return found;
                }
                for ( const AbsolutePath& root : table._listAssetFolder )
                {
                    found = bCookedOverlay ? findInCookedOverlay( table, root, lowerFile ) : AbsolutePath{};
                    if ( found.empty() )
                        found = findUnderRoot( root, lowerFile );
                    if ( found.empty() == false )
                        return found;
                }
#if defined( SW_PLATFORM_POSIX )
                if ( lowerFile != assetID )
                    found = rejectUppercaseContentFile( assetID, findAmongRoots( table._listAssetFolder, assetID ) );
#endif
                return found;
            }

            /**
             * @brief 원래 표기로만 찾은 @p found 가 콘텐츠 트리의 대문자 이름이면 오류를 남기고 빈 경로를 돌려줍니다(대소문자를 가리는 파일 시스템의 재시도 자리).
             * @details 콘텐츠 트리 이름은 소문자 규칙이고 만들 때 `validateLowercaseAssetName` 이 막는다. 손으로 넣은 대문자 파일을 원래 표기로 찾아 주면
             *          Windows(대소문자 무시)와 답이 갈린다 — 같은 규칙으로 거절해 로드 오류로 멈춘다(언리얼 쿠커의 대소문자 불일치 경고 자리). 붙인 디스크 도메인은 규칙 밖이다.
             */
            [[maybe_unused]] static AbsolutePath rejectUppercaseContentFile( string_view assetID, AbsolutePath found )
            {
                if ( found.empty() )
                    return found;
                const expected<void> lowercase = AssetPaths::validateLowercaseAssetName( found.str() );
                if ( lowercase.has_value() )
                    return found;
                SW_LOG_ERROR_ID( "AssetPaths.UppercaseContentFile", "'%#' resolves only to the uppercase file '%#' under Content/ - rename it to lowercase", assetID, found.str() );
                return {};
            }
        };
        static_assert( AssetPathsInternal::isOrderedByType(), "SW_CONTENT_TYPE_TABLE needs one row per ContentRootType in enum order (ContentFolders.json _typeFolders)" );
        static_assert( AssetPathsInternal::isOrderedByRole(), "SW_ASSET_DOMAIN_ROLE_TABLE needs one row per AssetDomainRole in enum order (ContentFolders.json _domainRoles)" );
        static_assert( AssetPathsInternal::kArrRoleRow[static_cast<size_t>( AssetDomainRole::ImportSource )]._name == AssetPathsInternal::getTypeRow( ContentRootType::Source )._prefix,
                       "the ImportSource role must name the source type of ContentFolders.json _typeFolders" );
        // Core 는 엔진 표를 읽기 전에 이 폴더로 빌드에 적힌 소스 트리 루트를 확인하고 콘텐츠 뿌리를 정한다(`ProcessRoots::findSourceTreeRoot` · `ProcessRoots::_content`).
        static_assert( string_view{ SW_CONTENT_FOLDER } == string_view{ constant::path::kContentFolder }, "Core's kContentFolder must match _contentFolder of ContentFolders.json" );

    } // namespace

    AssetPaths::AssetPaths()
        : _pState{ make_unique<State>() }
    {
    }

    AssetPaths::~AssetPaths() = default; // `State` 가 여기서 완전한 형식이다

    bool AssetPaths::openCookSession( const AbsolutePath& cookedFolder )
    {
        AssetPathsInternal::assertSerialPhase( "openCookSession" );
        const AbsolutePath  folder  = cookedFolder.empty() ? AbsolutePath{} : cookedFolder.join( {} );
        const AbsolutePath& root    = AssetPathsInternal::getTable( *_pState )._contentRootFolderPath;
        const AbsolutePath& current = AssetPathsInternal::getTable( *_pState )._cookedOverlayFolder;
        if ( folder.empty() )
        {
            SW_LOG_ERROR_ID( "AssetPaths.CookedFolderMissing", "Cannot open a cook session - the cooked folder is not an absolute path" );
            return false;
        }
        // 콘텐츠 루트 안의 쿠킹 폴더는 원본 트리를 둘로 보이게 한다(쿠킹본이 원본 훑기에 섞인다).
        if ( root.empty() == false && PathUtil::isPathUnderRoot( root.str(), folder.str(), RootInclusion::IncludeRoot ) )
        {
            SW_LOG_ERROR_ID( "AssetPaths.CookedFolderInsideContentRoot", "Cannot open a cook session - the cooked folder '%#' is inside the content root", folder.str() );
            return false;
        }
        if ( _pState->_cookSessionDepth.load( std::memory_order_acquire ) > 0 )
        {
            if ( current.isSamePath( folder ) == false )
            {
                SW_LOG_ERROR_ID( "AssetPaths.CookedFolderConflict", "Cannot open a cook session over '%#' - the open session covers '%#'", folder.str(), current.str() );
                return false;
            }
            _pState->_cookSessionDepth.fetch_add( 1, std::memory_order_acq_rel );
            return true;
        }
        (void)AssetPathsInternal::publishTable( *_pState, [&folder]( State::AssetPathTable& table )
        { table._cookedOverlayFolder = folder; } );
        clearPathCache();
        _pState->_cookSessionDepth.fetch_add( 1, std::memory_order_acq_rel );
        return true;
    }

    void AssetPaths::closeCookSession()
    {
        AssetPathsInternal::assertSerialPhase( "closeCookSession" );
        if ( _pState->_cookSessionDepth.load( std::memory_order_acquire ) <= 0 )
        {
            SW_LOG_ERROR_ID( "AssetPaths.CookSessionNotOpen", "Cannot close a cook session - none is open" );
            return;
        }
        if ( _pState->_cookSessionDepth.fetch_sub( 1, std::memory_order_acq_rel ) != 1 )
            return;
        (void)AssetPathsInternal::publishTable( *_pState, []( State::AssetPathTable& table )
        { table._cookedOverlayFolder = AbsolutePath{}; } );
        clearPathCache();
    }

    bool AssetPaths::isCookSessionOpen() const
    {
        return _pState->_cookSessionDepth.load( std::memory_order_acquire ) > 0;
    }

    uint64 AssetPaths::getReadContextRevision() const
    {
        return _pState->_readContextRevision.load( std::memory_order_acquire );
    }

    bool AssetPaths::isReadContextChanged( const string& key, uint64 sinceRevision ) const
    {
        ScopedLock<mutex> lock{ _pState->_readContextMutex };
        const auto        it = _pState->_mapChangedKeyToRevision.find( key );
        return it != _pState->_mapChangedKeyToRevision.end() && it->second > sinceRevision;
    }

    void AssetPaths::markReadContextChanged( const vector<string>& listKey )
    {
        ScopedLock<mutex> lock{ _pState->_readContextMutex };
        const uint64      revision = _pState->_readContextRevision.fetch_add( 1, std::memory_order_acq_rel ) + 1;
        for ( const string& key : listKey )
        {
            _pState->_mapChangedKeyToRevision[key] = revision;
        }
    }

    bool AssetPaths::isAssetIDChar( utf8 ch )
    {
        return CharUtil::isIdentifierChar( ch ) || CharUtil::isAnyOf( ch, "./-" );
    }

    bool AssetPaths::startsWithDomain( string_view path, const vector<string>& listDomain )
    {
        return ContainerUtil::containsIf( listDomain, [path]( const string& domain )
        { return isUnderDomain( path, domain ); } );
    }

    AssetDomainParts AssetPaths::parseDomain( string_view assetID )
    {
        const optional<AssetPathsInternal::IDParts> parts = AssetPathsInternal::splitAssetID( assetID );
        if ( parts.has_value() )
            return parts->_relative.empty() ? AssetDomainParts{ {}, assetID } : AssetDomainParts{ parts->_domain, parts->_relative };
        const size_t firstSlash = assetID.find( '/' );
        if ( firstSlash == string_view::npos )
            return AssetDomainParts{ {}, assetID };
        return AssetDomainParts{ assetID.substr( 0, firstSlash ), assetID.substr( firstSlash + 1 ) };
    }

    string_view AssetPaths::getDomainName( AssetDomainRole role )
    {
        SW_ASSERT( static_cast<size_t>( role ) < SW_COUNT_OF( AssetPathsInternal::kArrRoleRow ) );
        return AssetPathsInternal::kArrRoleRow[static_cast<size_t>( role )]._name;
    }

    bool AssetPaths::isScratchAssetID( string_view assetID )
    {
        const string_view scratchDomain = getDomainName( AssetDomainRole::Scratch );
        return StringUtil::equals( assetID, scratchDomain, TextCase::IgnoreCase ) || isUnderDomain( assetID, scratchDomain );
    }

    string AssetPaths::toContentAssetID( const AbsolutePath& contentRoot, string_view diskPath )
    {
        string              relative;
        const AbsolutePath& scratchFolder = getScratchFolderPath();
        if ( scratchFolder.empty() == false && PathUtil::tryMakePathUnderRoot( scratchFolder.str(), diskPath, relative ) )
            return PathUtil::joinPath( getDomainName( AssetDomainRole::Scratch ), relative );
        if ( contentRoot.empty() || PathUtil::tryMakePathUnderRoot( contentRoot.str(), diskPath, relative ) == false )
            return {};
        return AssetPathsInternal::makeAssetID( relative );
    }

    optional<AbsolutePath> AssetPaths::findContentRootOf( const AbsolutePath& diskPath )
    {
        const AbsolutePath& scratchFolder = getScratchFolderPath();
        if ( diskPath.empty() )
            return nullopt;
        if ( scratchFolder.empty() == false && PathUtil::isPathUnderRoot( scratchFolder.str(), diskPath.str(), RootInclusion::ExcludeRoot ) )
            return scratchFolder.getParent();
        for ( AbsolutePath folder = diskPath.getParent(); folder.empty() == false; )
        {
            if ( PathUtil::isSameDiskPath( PathUtil::getFileNamePart( folder.str() ), constant::path::kContentFolder ) )
                return folder;
            AbsolutePath parent = folder.getParent();
            if ( parent.str().size() >= folder.str().size() )
                break;
            folder = std::move( parent );
        }
        return nullopt;
    }

    string_view AssetPaths::findUnderDomain( string_view assetID, string_view domain )
    {
        const bool bUnder = assetID.size() > domain.size() + 1 && ( assetID[domain.size()] == '/' || assetID[domain.size()] == '\\' ) &&
                            StringUtil::startsWith( assetID, domain, TextCase::IgnoreCase );
        return bUnder ? assetID.substr( domain.size() + 1 ) : string_view{};
    }

    ContentRootType AssetPaths::findRootType( string_view assetID )
    {
        using Layout                             = AssetPathsInternal;
        const string_view            scratchRest = findUnderDomain( assetID, getDomainName( AssetDomainRole::Scratch ) );
        string_view                  rest        = scratchRest.empty() ? assetID : scratchRest;
        const string_view            head        = Layout::popComponent( rest );
        const Layout::TypeRow* const pType       = VectorUtil::findIf( Layout::kArrTypeRow, [head]( const Layout::TypeRow& row )
        { return Layout::isMark( head, row._prefix ); } );
        return pType == nullptr ? ContentRootType::Authored : pType->_type;
    }

    vector<string> AssetPaths::collectReferenceDomains()
    {
        vector<string> listDomain;
        for ( const AssetPathsInternal::DomainRow& row : AssetPathsInternal::kArrDomainRow )
        {
            listDomain.emplace_back( row._name );
        }
        listDomain.emplace_back( SW_CONTENT_DLC_DOMAIN );
        listDomain.emplace_back( AssetPathsInternal::getTypeRow( ContentRootType::Development )._prefix );
        return listDomain;
    }

    bool AssetPaths::isSearchDomain( string_view domain )
    {
        const string_view name = AssetPathsInternal::stripDevelopmentPrefix( domain );
        return AssetPathsInternal::findDomainRow( name ) != nullptr || AssetPathsInternal::isMark( name, SW_CONTENT_DLC_DOMAIN );
    }

    string AssetPaths::findDLCDomain( string_view assetID )
    {
        const optional<AssetPathsInternal::IDParts> parts = AssetPathsInternal::splitAssetID( assetID );
        if ( parts.has_value() == false || parts->_dlcName.empty() )
            return {};
        return PathUtil::joinPath( SW_CONTENT_DLC_DOMAIN, StringUtil::toLower( parts->_dlcName ) );
    }

    bool AssetPaths::isDLCPack( string_view packRoot )
    {
        const string dlcDomain = findDLCDomain( packRoot );
        return dlcDomain.empty() == false && StringUtil::equals( dlcDomain, PathRules::trimTrailingSlashes( packRoot ), TextCase::IgnoreCase );
    }

    AbsolutePath AssetPaths::joinContentPath( const AbsolutePath& contentRoot, string_view assetID )
    {
        if ( isScratchAssetID( assetID ) )
            return getScratchFolderPath().join( findUnderDomain( assetID, getDomainName( AssetDomainRole::Scratch ) ) );
        const optional<AssetPathsInternal::IDParts> parts = AssetPathsInternal::splitAssetID( assetID );
        if ( contentRoot.empty() || parts.has_value() == false )
            return {};
        return contentRoot.join( AssetPathsInternal::makeTypeFolder( *parts ) ).join( parts->_relative );
    }

    optional<AbsolutePath> AssetPaths::findContentRoot( const DiskPath& diskPath, string_view assetID )
    {
        string tail;
        if ( isScratchAssetID( assetID ) )
        {
            tail = assetID;
        }
        else
        {
            const optional<AssetPathsInternal::IDParts> parts = AssetPathsInternal::splitAssetID( assetID );
            if ( parts.has_value() == false )
                return nullopt;
            tail = PathUtil::joinPath( AssetPathsInternal::makeTypeFolder( *parts ), parts->_relative );
        }
        const string_view path = diskPath.str();
        if ( path.size() <= tail.size() + 1 )
            return nullopt;
        return FileUtil::toDiskPath( path.substr( 0, path.size() - tail.size() - 1 ) );
    }

    expected<void> AssetPaths::validateLowercaseAssetName( string_view diskPath )
    {
        // 에셋 id 는 소문자이고 디스크 이름이 곧 id 다 — 대문자 이름은 리눅스에서 id 로 다시 찾지 못하고 Windows 에서는 소문자 파일과 겹친다.
        string     relative;
        const bool bUnder = PathUtil::tryMakePathUnderRoot( ProcessRoots::get()._content.str(), diskPath, relative );
        if ( bUnder == false )
            return {}; // 콘텐츠 뿌리 밖(산출물 · 다른 붙인 디스크 도메인 · 임시 폴더)은 이 규칙이 아니다
        const bool bUppercase = ContainerUtil::containsIf( relative, []( utf8 ch )
        { return CharUtil::isUpper( ch ); } );
        if ( bUppercase )
            return unexpected( Error{ ErrorType::InvalidArgument, "a new file under Content/ must be lowercase - asset ids are lowercase (name it through toDiskPath / normalizeAssetID)", relative } );
        return {};
    }

    bool AssetPaths::isUnderSourceControl( string_view diskPath )
    {
        return PathUtil::isPathUnderRoot( ProcessRoots::get()._content.str(), diskPath, RootInclusion::IncludeRoot ); // 밖(산출물 · 빌드 · 임시 폴더)의 읽기 전용은 잠금이 아니다
    }

    bool AssetPaths::initialize( const vector<string>& listBasePriority )
    {
        // 콘텐츠 트리에 새로 생기는 이름은 소문자 — 쓰기 경로 하나가 막는다(입구마다 접는 것을 잊어도 대문자 파일이 생기지 않는다). 다시 불려도 한 번만 건다.
        if ( _pState->_createRuleSubscription.isActive() == false )
            _pState->_createRuleSubscription = FileWritePolicy::registerCreateRule( &AssetPaths::validateLowercaseAssetName );
        // 콘텐츠 트리의 읽기 전용 파일은 체크아웃하지 않은 파일이다 — 지우기 · 옮기기 · 덮는 복사가 모두 Core 입구에서 거절된다(임포트 정리 · 옮기기 · 삭제가 따로 묻지 않는다).
        if ( _pState->_checkoutRuleSubscription.isActive() == false )
            _pState->_checkoutRuleSubscription = FileWritePolicy::registerCheckoutRule( &AssetPaths::isUnderSourceControl );
        // `_bInitialized` 는 "시작했다" 가 아니라 "성공했다" 를 뜻한다 — 루트를 못 찾아 false 로 나가면 다음 호출이 다시 찾는다.
        // 예전에는 프로세스 정적이라 `call_once` 로 막았다. 이제 부르는 쪽은 이 객체의 소유자 하나(기동의 직렬 구간)라 겹치지 않는다.
        if ( _pState->_bInitialized )
            return true;
        clearPathCache();

        // 루트는 실행 파일 위치로 한 번 정한 것이다(`ProcessRoots`) - 작업 폴더에서 위로 찾지 않는다(작업 폴더를 바꾸고 띄우면 다른 저장소를 열었다).
        const AbsolutePath rootPath = ProcessRoots::get()._project;
        SW_LOG_INFO_ID( "AssetPaths.RootFolder", "RootFolder : %#", rootPath.str() );
        // Content/ 최상위 루트. 모든 도메인은 이 아래에서 이름으로 푼다.
        // 패키지에는 `Content` 가 없다(팩만) - 그때 느슨한 콘텐츠 루트는 비어 있다.
        const AbsolutePath contentRootFolderPath = FileUtil::isFolder( ProcessRoots::get()._content ) ? ProcessRoots::get()._content : AbsolutePath{};

        vector<string> listSearchPriority = AssetPathsInternal::getTable( *_pState )._listSearchPriority;
        if ( listSearchPriority.empty() )
        {
            // 설정을 읽기 전이라 소유자가 베이크한 설정 사본의 검색 순서를 넘긴다. 실행 중 값은 `AssetManager::mountContent` 가 다시 넣는다.
            if ( listBasePriority.empty() )
            {
                SW_LOG_ERROR_ID( "AssetPaths.SearchPriorityMissing", "AssetPaths::initialize got no asset search priority - no asset can be found" );
                return false; // 플래그를 켜지 않고 false 를 반환한다.
            }
            listSearchPriority = listBasePriority;
        }

        // 루트 · 우선순위 · 검색 루트를 한 표로 한 번에 갈아 끼운다(읽는 쪽이 새 루트와 옛 검색 루트를 섞어 보지 않는다). 기동 때는 게임 프리셋 전이라 활성 팩이 없다.
        vector<AbsolutePath> listAssetFolder = AssetPathsInternal::makeAssetFolders( contentRootFolderPath, listSearchPriority );
        (void)AssetPathsInternal::publishTable( *_pState, [&]( State::AssetPathTable& table )
        {
            table._contentRootFolderPath = contentRootFolderPath;
            table._listSearchPriority    = std::move( listSearchPriority );
            table._listAssetFolder       = std::move( listAssetFolder );
        } );
        clearPathCache();

        // 여기까지 와야 상태가 모두 채워진 것이다.
        _pState->_bInitialized = SW_TRUE;
        return true;
    }

    bool AssetPaths::isInitialized() const
    {
        return _pState->_bInitialized;
    }

    optional<DiskPath> AssetPaths::findLooseFile( string_view assetID ) const
    {
        // 에셋 id 만 받는다 - 디스크 경로를 받아 있으면 그대로 돌려주던 길은 "id 인가 디스크 경로인가" 를 추측하게 했다(디스크 경로는 `AbsolutePath::tryMake`).
        // 루트 밖으로 나가는 id 는 풀지 않는다(`readAssetCommon` 과 같은 규칙).
        const bool bUnderRoot = assetID.empty() == false && PathUtil::isAbsolutePath( assetID ) == false && PathUtil::hasParentComponent( assetID ) == false;
        if ( bUnderRoot == false || AssetPathsInternal::hasForbiddenIDChar( assetID ) )
            return nullopt;

        State& state = *_pState;
        // 원문 키다 — 해시만 비교하면 충돌한 다른 파일의 경로를 조용히 돌려준다.
        string cacheKey( assetID );

        // 세대는 찾기 전에 잡는다 — 찾는 동안 검색 목록이 바뀌었거나 파일이 만들어졌으면 이 결과는 낡은 채로 저장되지 못하거나(목록) 다음 조회에서 버려진다(음성).
        const State::PathCacheGeneration generation = AssetPathsInternal::captureGeneration( state );
        {
            AbsolutePath cached;
            if ( AssetPathsInternal::tryGetResolved( state, cacheKey, cached ) )
            {
                AssetPathsInternal::getPathStats().recordHit();
                if ( cached.empty() )
                    AssetPathsInternal::getMissingStats().recordHit();
                return cached.empty() ? nullopt : optional<DiskPath>{ std::move( cached ) };
            }
        }
        AssetPathsInternal::getPathStats().recordMiss();

        // 쿠킹 폴더를 덮는 동안의 칸은 덮는 층을 켜고 끌 때(`openCookSession` · `closeCookSession` 의 `clearPathCache`) 버려진다. 쿠킹이 새로 쓴 산출물은
        // `FileUtil` 의 만든 횟수가 올라 "없음" 칸이 낡는다. 파일 감시(`FileChangeWatcher`)는 콘텐츠 트리만 보지만 쿠킹 폴더는 이 프로세스가 쓰므로 감시가 필요 없다.
        const string lowerFile = PathUtil::normalizePath( assetID ).str();
        AbsolutePath found     = AssetPathsInternal::resolveLoose( state, assetID, lowerFile, true );

        if ( found.empty() )
            AssetPathsInternal::getMissingStats().recordMiss();
        // 없음도 저장한다(음성 결과) — 같은 없는 파일을 묻는 호출(선택적 파일 · 팩에만 있는 에셋)이 매번 모든 검색 루트를 훑지 않게.
        AssetPathsInternal::storeResolved( state, std::move( cacheKey ), found, generation );
        return found.empty() ? nullopt : optional<DiskPath>{ std::move( found ) };
    }

    void AssetPaths::collectLooseFolders( string_view folderID, vector<DiskPath>& outListFolder ) const
    {
        outListFolder.clear();
        const bool bUnderRoot = folderID.empty() == false && PathUtil::isAbsolutePath( folderID ) == false && PathUtil::hasParentComponent( folderID ) == false;
        if ( bUnderRoot == false || AssetPathsInternal::hasForbiddenIDChar( folderID ) )
            return;
        State&       state       = *_pState;
        const string lowerFolder = PathUtil::normalizePath( folderID ).str();
        if ( AssetPathsInternal::mapGlobalIDToRoot( state, lowerFolder ).has_value() )
        {
            // 도메인이 정해진 id 는 폴더가 하나다 — 대소문자 처리까지 하는 `findLooseFile` 로 푼다.
            const optional<DiskPath> found = findLooseFile( folderID );
            if ( found.has_value() && FileUtil::isFolder( *found ) )
                outListFolder.push_back( *found );
            return;
        }
        const string rawFolder = PathUtil::normalizeSeparators( folderID );
        for ( const AbsolutePath& root : AssetPathsInternal::getTable( state )._listAssetFolder )
        {
            // 콘텐츠 트리는 소문자 규칙이다. 원래 표기는 대소문자를 가리는 파일시스템에서 소문자로 못 찾았을 때만 본다.
            AbsolutePath found = AssetPathsInternal::findUnderRoot( root, lowerFolder );
            if ( found.empty() && rawFolder != lowerFolder )
                found = AssetPathsInternal::findUnderRoot( root, rawFolder );
            if ( found.empty() == false && FileUtil::isFolder( found ) )
                outListFolder.push_back( std::move( found ) );
        }
    }

    string AssetPaths::toAssetID( const DiskPath& diskPath ) const
    {
        if ( diskPath.empty() )
            return {};
        // `DiskPath` 는 만들 때 `.` · `..` 를 접은 정규형이다 — 글로 되돌려 다시 풀지 않는다(접지 않은 글이면 루트 밖을 안으로 볼 수 있었다).
        const DiskPath& absolutePath = diskPath;
        // 작업 도메인이 먼저다 — 그 폴더는 실행 산출물 폴더 아래라 시나리오가 붙인 `automation` 도메인도 품는다.
        string underScratch;
        if ( PathUtil::tryMakePathUnderRoot( getScratchFolderPath().str(), absolutePath.str(), underScratch ) )
            return makeAssetID( getDomainName( AssetDomainRole::Scratch ), underScratch );
        string domainID;
        // 붙인 디스크 도메인(시나리오의 `automation/` 등) 아래면 그 도메인의 id 다 — 에셋 입구는 OS 경로를 받지 않는다.
        if ( AssetPathsInternal::tryGetDiskDomainID( *_pState, absolutePath, domainID ) )
            return domainID;
        return normalizeAssetID( toContentAssetID( getRootFolderPath(), absolutePath.str() ) );
    }

    string AssetPaths::normalizeAssetID( string_view text )
    {
        if ( PathUtil::isAbsolutePath( text ) )
            return {}; // 디스크 경로는 id 가 아니다 - 바꾸는 길은 `toAssetID` 하나다
        if ( AssetPathsInternal::hasForbiddenIDChar( text ) )
            return {};
        string id = PathUtil::normalizePath( text ).str();
        while ( StringUtil::startsWith( id, "./" ) )
        {
            id.erase( 0, 2 );
        }
        const bool bUnsafeID = id.empty() || id == "." || id == ".." || StringUtil::startsWith( id, "../" ) || id.find( "/../" ) != string::npos ||
                               StringUtil::endsWith( id, "/.." );
        if ( bUnsafeID )
            id.clear();
        return id;
    }

    string AssetPaths::makeAssetID( string_view domain, string_view domainRelativePath )
    {
        return normalizeAssetID( PathUtil::joinPath( domain, domainRelativePath ) );
    }

    optional<DiskPath> AssetPaths::toDiskPath( string_view assetID ) const
    {
        const string id = normalizeAssetID( assetID );
        if ( id.empty() )
        {
            SW_LOG_ERROR_ID( "AssetPaths.WriteNotAssetID", "'%#' is not an asset id (a disk path, empty, leaving the tree with '..' or holding ':' or NUL) - nothing is written there", assetID );
            return nullopt;
        }
        // 이미 있는 파일이면 그 디스크 경로가 답이다(덮어쓸 자리). 상대 키는 읽기가 검색 순서로 고른 그 파일이다.
        // 쿠킹 폴더를 덮는 동안에는 덮는 층을 빼고 찾는다(층은 읽기 전용이다. 원본 자리에 쓴다).
        const bool         bCookedOverlay = AssetPathsInternal::getTable( *_pState )._cookedOverlayFolder.empty() == false;
        optional<DiskPath> existing       = bCookedOverlay ? optional<DiskPath>{} : findLooseFile( id );
        if ( bCookedOverlay )
        {
            AbsolutePath source = AssetPathsInternal::resolveLoose( *_pState, id, id, false );
            if ( source.empty() == false )
                existing = std::move( source );
        }
        if ( existing.has_value() )
            return existing;
        const optional<State::DomainLocation> location = AssetPathsInternal::mapGlobalIDToRoot( *_pState, id );
        if ( location.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetPaths.WriteRelativeKeyMissing", "'%#' is a relative key with no file yet - give the domain (e.g. game/%#) to create it", assetID, id );
            return nullopt;
        }
        AbsolutePath result = location->makePath();
        // 붙인 디스크 도메인의 폴더는 대소문자가 섞일 수 있다. 대소문자를 구분하는 파일 시스템에서 소문자 키를 그대로 이으면 이미 있는 폴더 옆에 대소문자만 다른 새 폴더가 생기므로,
        // 있는 성분은 디스크 표기를 쓰고 없는 성분부터는 id 의 표기를 쓴다. 콘텐츠 트리의 도메인은 소문자 규칙이라 훑지 않고 새 성분도 소문자다(Windows 도 그대로 소문자로 잇는다).
        if constexpr ( AssetPathsInternal::kCaseSensitiveFileSystem )
        {
            const optional<State::DomainLocation> mounted = AssetPathsInternal::findMountedDiskDomain( *_pState, id );
            if ( mounted.has_value() )
                result = FileUtil::makePathIgnoringCase( mounted->_root, mounted->_key );
        }
        if ( result.empty() )
        {
            SW_LOG_ERROR_ID( "AssetPaths.WriteResolvedNotAbsolute", "'%#' resolved to '%#', which is not an absolute disk path", assetID, location->_key );
            return nullopt;
        }
        return result;
    }

    bool AssetPaths::mountDiskDomain( string_view domainName, const AbsolutePath& diskFolder )
    {
        const string domain       = PathUtil::normalizePath( domainName ).str();
        const bool   bInvalidName = domain.empty() || domain.find_first_of( "/\\:" ) != string::npos || domain == "." || domain == "..";
        if ( bInvalidName )
        {
            SW_LOG_ERROR_ID( "AssetPaths.MountNameInvalid", "Cannot mount disk domain '%#' - the name is one path component without ':'", domainName );
            return false;
        }
        const AbsolutePath folder = diskFolder.empty() ? AbsolutePath{} : diskFolder.join( {} );
        if ( folder.empty() || FileUtil::isFolder( folder ) == false )
        {
            SW_LOG_ERROR_ID( "AssetPaths.MountFolderMissing", "Cannot mount disk domain '%#' - '%#' is not an existing absolute folder", domainName, diskFolder.str() );
            return false;
        }
        const AbsolutePath& root = AssetPathsInternal::getTable( *_pState )._contentRootFolderPath;
        if ( root.empty() == false && PathUtil::isPathUnderRoot( root.str(), folder.str(), RootInclusion::IncludeRoot ) )
        {
            SW_LOG_ERROR_ID( "AssetPaths.MountInsideContentRoot", "Cannot mount disk domain '%#' - '%#' is inside the content root (packs-only builds would read loose assets)", domainName, diskFolder.str() );
            return false;
        }
        // 락 안에서는 목록만 만지고, 오류는 이미 붙은 폴더를 적어 두었다가 락을 놓은 뒤에 남긴다(락을 쥔 채 로그를 부르지 않는다 — 로그 백엔드가 무엇을 하든
        // 이 락과 얽히지 않게 한다).
        State&       state = *_pState;
        AbsolutePath conflictFolder;
        bool         bConflict{ false };
        {
            ScopedLock<mutex> lock{ state._diskDomainMutex };
            for ( const State::MountedDiskDomain& mounted : state._listDiskDomain )
            {
                if ( mounted._domain != domain )
                    continue;
                if ( mounted._folder.isSamePath( folder ) ) // 디스크 폴더다 — 접은 키로 견주면 리눅스에서 대소문자만 다른 폴더가 같아진다
                    return true;
                conflictFolder = mounted._folder;
                bConflict      = true;
                break;
            }
            if ( bConflict == false )
            {
                state._listDiskDomain.push_back( State::MountedDiskDomain{ domain, folder } );
                state._diskDomainCount.store( static_cast<uint32>( state._listDiskDomain.size() ), std::memory_order_release );
                state._diskDomainGeneration.fetch_add( 1, std::memory_order_release );
            }
        }
        if ( bConflict )
        {
            SW_LOG_ERROR_ID( "AssetPaths.MountConflict", "Cannot mount disk domain '%#' at '%#' - it is already mounted at '%#'", domainName, diskFolder.str(), conflictFolder.str() );
            return false;
        }
        clearPathCache();
        return true;
    }

    bool AssetPaths::unmountDiskDomain( string_view domainName )
    {
        const string domain = PathUtil::normalizePath( domainName ).str();
        State&       state  = *_pState;
        bool         bFound{ false };
        {
            ScopedLock<mutex> lock{ state._diskDomainMutex };
            for ( auto it = state._listDiskDomain.begin(); it != state._listDiskDomain.end(); ++it )
            {
                if ( it->_domain == domain )
                {
                    state._listDiskDomain.erase( it );
                    state._diskDomainCount.store( static_cast<uint32>( state._listDiskDomain.size() ), std::memory_order_release );
                    state._diskDomainGeneration.fetch_add( 1, std::memory_order_release );
                    bFound = true;
                    break;
                }
            }
        }
        if ( bFound == false )
        {
            SW_LOG_ERROR_ID( "AssetPaths.DomainNotMounted", "Cannot unmount disk domain '%#' - it is not mounted", domainName );
            return false;
        }
        clearPathCache();
        state._onDiskDomainUnmounted.broadcast( domain );
        return true;
    }

    const IContentFileSource& AssetPaths::getFileSource() const
    {
        const IContentFileSource* const pSource = _pState->_fileSourceSlot.get();
        if ( pSource != nullptr )
            return *pSource;
#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_WEB )
        // 웹의 팩은 가상 파일 시스템 `/Packs` 에 있어 경로로 열린다(패키징이 미리 올리고 청크는 `WebPackChunkSource` 가 쓴다).
        return _pState->_diskFileSource;
#elif defined( SW_PLATFORM_ANDROID )
        // 팩이 APK 안이라 경로로 열리지 않는다 — 호스트가 소스(AAsset)를 넘겨야 한다(`AppEntry::run`).
        FatalFormat::reportFatalError( "No content file source is bound on this platform" );
#else
    #error "Unsupported platform"
#endif
    }

    AssetPaths::FileSourceSubscription AssetPaths::setFileSource( const IContentFileSource* pSource )
    {
        return _pState->_fileSourceSlot.bind( pSource );
    }

    DiskDomainUnmountedEvent& AssetPaths::onDiskDomainUnmounted()
    {
        return _pState->_onDiskDomainUnmounted;
    }

    bool AssetPaths::isMountedDiskDomainID( string_view assetID ) const
    {
        if ( _pState->_diskDomainCount.load( std::memory_order_acquire ) == 0 )
            return false;
        return assetID.empty() == false && PathUtil::isAbsolutePath( assetID ) == false &&
               AssetPathsInternal::findMountedDiskDomain( *_pState, PathUtil::normalizePath( assetID ).str() ).has_value();
    }

    uint64 AssetPaths::getDiskDomainGeneration() const
    {
        return _pState->_diskDomainGeneration.load( std::memory_order_acquire );
    }

    void AssetPaths::collectMountedDiskDomains( vector<string>& outListDomain ) const
    {
        outListDomain.clear();
        ScopedLock<mutex> lock{ _pState->_diskDomainMutex };
        for ( const State::MountedDiskDomain& mounted : _pState->_listDiskDomain )
        {
            outListDomain.push_back( mounted._domain );
        }
    }

    const AbsolutePath& AssetPaths::getScratchFolderPath()
    {
        // 실행 뿌리는 프로세스 동안 바뀌지 않는다(`ProcessRoots`) — 한 번 잇는다.
        static const AbsolutePath s_scratchFolderPath = ProcessRoots::get()._run.join( getDomainName( AssetDomainRole::Scratch ) );
        return s_scratchFolderPath;
    }

    const AbsolutePath& AssetPaths::getRootFolderPath() const
    {
        return AssetPathsInternal::getTable( *_pState )._contentRootFolderPath; // 표는 놓지 않으므로 참조가 유효하다
    }

    const AbsolutePath& AssetPaths::getRootFolderPathFor( string_view assetID ) const
    {
        return isScratchAssetID( assetID ) ? ProcessRoots::get()._run : getRootFolderPath();
    }

    bool AssetPaths::setSearchPriority( const vector<string>& listPriority )
    {
        if ( listPriority.empty() )
            return false;

        // 첫 `initialize()` 는 소유자의 기동(직렬)에서 표를 짓는다 — 성공 표시가 서기 전의 호출은 단언 대상이 아니다.
        if ( _pState->_bInitialized )
            AssetPathsInternal::assertSerialPhase( "setSearchPriority" );

        // 검색 루트는 디스크를 보고 짓는다 — 잠금 밖에서 지은 뒤 우선순위와 함께 한 표로 갈아 끼운다.
        vector<AbsolutePath> listAssetFolder = AssetPathsInternal::makeAssetFolders( AssetPathsInternal::getTable( *_pState )._contentRootFolderPath, listPriority );
        (void)AssetPathsInternal::publishTable( *_pState, [&]( State::AssetPathTable& table )
        {
            table._listSearchPriority = listPriority;
            if ( table._contentRootFolderPath.empty() == false )
                table._listAssetFolder = std::move( listAssetFolder );
        } );
        clearPathCache();
        return true;
    }

    const vector<string>& AssetPaths::getSearchPriority() const
    {
        return AssetPathsInternal::getTable( *_pState )._listSearchPriority;
    }

    void AssetPaths::clearPathCache()
    {
        State&                  state = *_pState;
        const CacheStatsHandle& stats = AssetPathsInternal::getPathStats();
        ScopedLock<mutex>       lock( state._cacheMutex );
        // `clear()` 는 버킷 · 밀집 배열을 남긴다 — 검색 목록이 바뀐 뒤의 캐시가 자란 만큼 남지 않게 저장소까지 놓는다. 끝의 반납은 이 객체의 소멸이 한다.
        // 세대를 올려, 이 순간 이전의 검색 목록으로 풀던 호출이 결과를 새 캐시에 넣지 못하게 한다(`storeResolved`).
        ++state._layoutGeneration;
        stats.addItemCount( -static_cast<int64>( state._mapResolvedPath.size() ) );
        stats.recordClear();
        state._mapResolvedPath   = unordered_map<string, State::ResolvedEntry>{};
        state._missingEntryCount = 0;
    }

    void AssetPaths::setHostTarget( BuildTarget target )
    {
        AssetPathsInternal::assertSerialPhase( "setHostTarget" );
        uint32 excludedCount = 0;
#define SW_COUNT_HOST_EXCLUDED_GROUP( Target, Group ) excludedCount += target == BuildTarget::Target ? 1u : 0u;
        SW_TARGET_EXCLUDED_GROUP_TABLE( SW_COUNT_HOST_EXCLUDED_GROUP )
#undef SW_COUNT_HOST_EXCLUDED_GROUP
        const optional<BuildTarget> excludingTarget = excludedCount > 0 ? optional<BuildTarget>{ target } : nullopt;
        (void)AssetPathsInternal::publishTable( *_pState, [&excludingTarget]( State::AssetPathTable& table )
        { table._excludingHostTarget = excludingTarget; } );
        if ( excludedCount > 0 )
            SW_LOG_INFO_ID( "AssetPaths.HostTargetDoesNot", "Host target %# does not read %# asset groups", BuildTargetInfo::getName( target ), excludedCount );
    }

    bool AssetPaths::isExcludedForHost( string_view assetPath ) const
    {
        const optional<BuildTarget>& excludingTarget = AssetPathsInternal::getTable( *_pState )._excludingHostTarget; // 표 하나를 잡아 그 안에서 읽는다
        return excludingTarget.has_value() && isExcludedForTarget( *excludingTarget, assetPath );
    }

    bool AssetPaths::isExcludedForTarget( BuildTarget target, string_view assetPath )
    {
        const string_view group = AssetTypeRegistry::findExcludeGroup( assetPath );
        if ( group.empty() )
            return false;
#define SW_MATCH_TARGET_EXCLUDED_GROUP( Target, Group )                                               \
    if ( target == BuildTarget::Target && StringUtil::equals( group, #Group, TextCase::IgnoreCase ) ) \
        return true;
        SW_TARGET_EXCLUDED_GROUP_TABLE( SW_MATCH_TARGET_EXCLUDED_GROUP )
#undef SW_MATCH_TARGET_EXCLUDED_GROUP
        return false;
    }

    vector<string> AssetPaths::collectContentDomains( const AbsolutePath& contentRoot, const vector<ContentRootType>& listType )
    {
        using Layout = AssetPathsInternal;
        vector<string> listLayer;
        for ( const Layout::DomainRow& row : Layout::kArrDomainRow )
        {
            listLayer.emplace_back( row._name );
        }
        for ( const string& name : Layout::collectDLCNames( contentRoot ) )
        {
            listLayer.push_back( PathUtil::joinPath( SW_CONTENT_DLC_DOMAIN, name ) );
        }
        vector<string> listDomain;
        for ( const string& layer : listLayer )
        {
            for ( const ContentRootType type : listType )
            {
                const string_view prefix = Layout::getTypeRow( type )._prefix;
                string            domain = prefix.empty() ? layer : PathUtil::joinPath( prefix, layer );
                if ( FileUtil::isFolder( joinContentPath( contentRoot, domain ) ) ) // 개발 전용 · 원본 폴더는 배포 체크아웃에 없을 수 있다
                    listDomain.push_back( std::move( domain ) );
            }
        }
        return listDomain;
    }

    vector<string> AssetPaths::collectProjectDomains( const AbsolutePath& contentRoot )
    {
        vector<string> listDomain = collectContentDomains( contentRoot, { ContentRootType::Authored, ContentRootType::Development } );
        VectorUtil::removeIf( listDomain, []( const string& domain )
        {
            const bool bProject = domain == constant::path::kGamePack || isUnderDomain( domain, SW_CONTENT_DLC_DOMAIN ) || findRootType( domain ) == ContentRootType::Development;
            return bProject == false;
        } );
        return listDomain;
    }

    bool AssetPaths::collectContentFiles( const AbsolutePath& contentRoot, string_view extension, vector<AbsolutePath>& outListFile )
    {
        if ( FileUtil::isFolder( contentRoot ) == false )
            return false;
        for ( const string& domain : collectContentDomains( contentRoot, { ContentRootType::Authored, ContentRootType::Development } ) )
        {
            vector<AbsolutePath> listDomainFile;
            if ( FileUtil::collectFiles( joinContentPath( contentRoot, domain ), extension, listDomainFile, ScanDepth::Recursive ) == false )
                return false;
            outListFile.insert( outListFile.end(), listDomainFile.begin(), listDomainFile.end() );
        }
        return true;
    }

    bool AssetPaths::collectContentAssetIDs( const AbsolutePath& contentRoot, string_view extension, vector<string>& outListAssetID )
    {
        vector<AbsolutePath> listFile;
        if ( FileUtil::isFolder( contentRoot ) && collectContentFiles( contentRoot, extension, listFile ) == false )
            return false;
        bool bAllUnderRoot = true;
        for ( const AbsolutePath& filePath : listFile )
        {
            string assetID = toContentAssetID( contentRoot, filePath.str() );
            if ( assetID.empty() )
            {
                SW_LOG_ERROR_ID( "AssetPaths.FileOutsideContentRoot", "'%#' 이(가) 콘텐츠 루트 '%#' 아래가 아니다", filePath.str(), contentRoot.str() );
                bAllUnderRoot = false;
                continue;
            }
            outListAssetID.push_back( std::move( assetID ) );
        }
        return bAllUnderRoot;
    }
} // namespace sw
