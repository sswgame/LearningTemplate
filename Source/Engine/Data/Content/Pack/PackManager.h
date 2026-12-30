#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Data/Content/ContentSource.h"
#include "Engine/Data/Content/Pack/PackChunkManifest.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"
#include "Engine/Data/Content/Pack/PackReader.h"

#include "sw/config/BuildTarget.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetReadOrigin;
    class IContentFileSource;

    /**
     * @brief 유료 DLC 소유권을 확인하는 델리게이트입니다(스팀 · 에픽 · 콘솔 플랫폼 서비스 연동용).
     * @param dlcAppID 확인할 DLC 식별자
     * @return 소유가 확인되면 true, 구매하지 않았으면 false
     */
    SW_DECLARE_DELEGATE( bool, DLCEntitlementDelegate, uint32 );

    /**
     * @class PackManager
     * @brief 여러 .pack 파일을 우선순위 스택으로 마운트하고 O(1) VFS 읽기를 제공하는 매니저입니다.
     */
    REFLECT( DevReflect )
    class SW_API PackManager
    {
    public:
        /**
         * @struct MountedPack
         * @brief VFS 에 마운트된 팩 하나와 그 우선순위입니다.
         */
        struct MountedPack
        {
            string                 _domainName{};          ///< 팩이 적은 마운트 도메인(`engine` · `common` · `game`). 패치 팩은 빈 글이다(항목이 전체 경로)
            int32                  _priority{ 0 };         ///< 높을수록 우선 탐색
            shared_ptr<PackReader> _pReader;               ///< 읽는 쪽이 잠금 밖에서 쓰는 동안 언마운트돼도 살아 있게 함께 든다
            vector<uint64>         _listRemovedPathHash{}; ///< 패치 팩이 지운 전체 경로의 해시(정렬). 이 팩보다 낮은 우선순위의 같은 경로를 가린다(`mountPatchPack`)
        };

        /**
         * @struct FolderScan
         * @brief 팩 폴더 하나를 훑어 읽은 값입니다. `readFolder` 가 바이너리 목록 파일을 읽어 채우고, `PackManager::mountPackFolder` 가 받아 마운트합니다.
         */
        struct SW_API FolderScan
        {
            AbsolutePath              _packsFolder{};        ///< 훑은 팩 폴더
            vector<DiskPath>          _listDomainFile{};     ///< 도메인 폴더(`PackFolderLayout::findDomainFolder`)의 파일. 기동 때 마운트하는 팩은 여기서만 고른다
            vector<PackPatchManifest> _listPatchManifest{};  ///< 팩 폴더 바로 아래의 패치 목록(`*.packpatch`)
            optional<PackBuildRecord> _installedBuild{};     ///< 설치된 빌드의 기록(`PackBuildRecord::kFileName`). 패치 목록이 있을 때만 읽고, 파일이 없으면 비어 있다
            vector<string>            _listRequiredDomain{}; ///< 꼭 붙어야 하는 도메인(엔진 · 활성 게임 팩). 폴더 목록은 모르므로 기동(`AssetManager`)이 채운다

            /**
             * @brief 팩 폴더 @p packsFolder 의 도메인 폴더 파일을 모으고 패치 목록을 읽습니다. 패치 목록이 있으면 설치된 빌드의 기록(`PackBuildRecord::kFileName`)도 읽습니다.
             * @details 파일은 콘텐츠 소스 @p source 로 읽는다. 디스크 경로로 열리지 않는 팩(APK 안의 팩)도 같은 길이다.
             *          빌드 기록 파일이 없으면 비워 두고 true 다. 기본 팩을 마운트한 뒤 패치를 얹을 때 마운트가 오류로 멈춘다.
             *          청크 목록은 도메인 팩 안의 항목이라 마운트가 읽는다(`PackManager::mountPackFolder`). 패치 목록의 서명도 마운트가 본다.
             *          언리얼도 pak 마운트(`FPakPlatformFile`)와 청크 · 패치 목록 읽기(ChunkDownloader 매니페스트)를 나눈다 — 이 값이 그 경계다.
             * @return 폴더가 없거나 도메인 폴더의 파일이 없거나, 목록을 다 훑지 못했거나, 패치 목록 · 기록 하나라도 읽지 못하면 false 입니다(이유는 로그로 남긴다).
             *         그러면 팩을 하나도 마운트하지 않는다.
             */
            [[nodiscard]] static bool readFolder( const IContentFileSource& source, const AbsolutePath& packsFolder, FolderScan& outScan );
        };

        REFLECT_BODY( DevReflect );
        /** @brief @p fileSource 로 팩 파일을 엽니다. 관리자보다 오래 살아야 하므로 임시 객체는 받지 않는다. */
        explicit PackManager( const IContentFileSource& fileSource );
        explicit PackManager( const IContentFileSource&& fileSource ) = delete;
        ~PackManager();

        PackManager( const PackManager& )            = delete;
        PackManager& operator=( const PackManager& ) = delete;

        // 잠금 · 원자값 · 제공자 구독을 든 관리자는 옮길 일이 없다. 옮기면 서명 신뢰 · 구독이 따라가지 않아 받은 쪽이 서명 없는 패치를 붙였다.
        PackManager( PackManager&& )            = delete;
        PackManager& operator=( PackManager&& ) = delete;

        /**
         * @brief 패치 팩(팩 단위 차분 배포)을 마운트합니다. 팩이 담은 바뀐 파일이 아래 팩을 덮고, @p listRemovedPath 의 경로는 아래 팩에 있어도 없는 것으로 봅니다.
         * @details 지움 목록은 패치 목록 파일(`PackPatchManifest::_listRemovedPath`)에서 온다. 지운 경로는 전체 가상 경로이며 도메인 팩의 도메인을 뗀 항목도 가린다.
         *          낱개 파일(`setContentSource`)은 가리지 않는다 — 패치는 배포 구성(팩만 읽음)의 일이다.
         * @param priority 우선순위 가중치(덮을 팩들보다 높게). 패치 팩은 도메인이 없어 기본값을 정할 수 없으므로 0 이하면 오류로 붙이지 않는다(`Pack.PatchNoPriority`)
         * @param pTrust 서명 채널이면 서명을 확인한 목록의 색인 요약(`PackPatchManifest::verify`). 있으면 리더가 색인 · 블록 요약을 견준다(`PackReader::open`)
         * @return 마운트에 성공하면 true 입니다(`mountPack` 과 같은 실패 규칙).
         */
        [[nodiscard]] bool mountPatchPack( const DiskPath& packFilePath, int32 priority, const vector<string>& listRemovedPath, const PackIndexTrust* pTrust = nullptr );
        /**
         * @brief 청크 목록(`getChunkManifest`)에 든 미룬 청크 팩 @p packFileName(파일 이름)을 팩 폴더의 `chunks/` 에서 마운트합니다. 씬을 열 때 `PackChunkLoader` 가 부른다.
         * @details 서명 채널(`setPatchTrust`)이면 목록의 색인 요약(`PackChunkPackFile::_indexSHA256`)으로 연다. 목록은 읽을 때 서명을 확인했으므로(`FolderScan::readFolder`)
         *          디스크에 있던 청크도 받은 청크도 서명한 바이트만 붙는다. 신뢰 설정이 없는 채널은 `mountPack` 과 같다.
         * @return 목록에 없는 팩이거나, 신뢰의 제공자가 내려갔거나, 마운트가 지면 이유를 남기고 false 입니다.
         */
        [[nodiscard]] bool mountChunkPack( string_view packFileName );

        /**
         * @brief 마운트된 .pack 파일을 언마운트하고 닫습니다.
         */
        bool unmountPack( const DiskPath& packFilePath );

        /**
         * @brief 마운트된 팩을 모두 언마운트합니다.
         */
        void unmountAll();

        /**
         * @brief 마운트된 팩 전체에서 가상 상대 경로의 파일이 있는지 확인합니다.
         */
        bool hasFile( string_view relativePath ) const;
        /**
         * @brief 패치 팩(도메인 없이 전체 경로로 담은 팩 — 패치 사슬 · 모드)이 전체 경로 @p relativePath 를 가지면 true 입니다. 패치 팩이 없으면 잠금 없이 false 다.
         * @details 낱개 파일을 먼저 읽는 구성(소스 구성 · 붙인 디스크 도메인)에서 에셋 입구(`AssetIO`)가 패치 팩을 낱개 파일보다 먼저 보게 하는 질의다 —
         *          언리얼 pak 이 낱개 파일 위에 서고(`FPakPlatformFile`), Godot 의 `load_resource_pack( replace_files )` 가 `res://` 를 덮는 것과 같은 자리다.
         *          그러지 않으면 소스 구성에서 모드의 덮어쓰기가 조용히 빠진다.
         */
        bool hasPatchFile( string_view relativePath ) const;
        /** @brief 패치 팩이 하나라도 마운트돼 있으면 true 입니다(잠금 없음). 소스 구성의 모든 읽기가 이것으로 패치 질의를 건너뛴다. */
        bool hasPatchPacks() const { return _patchPackCount.load( std::memory_order_acquire ) != 0; }
        /** @brief 마운트된 팩 가운데 가장 높은 우선순위입니다. 팩이 없으면 0 입니다. 그 위에 올릴 팩(모드)의 우선순위를 정할 때 씁니다. */
        int32 getTopPriority() const;

        /**
         * @brief 마운트된 팩 전체에서 @p relativeFolder 바로 아래 항목(하위 폴더 안은 빼고)의 에셋 경로를 @p outListPath 뒤에 덧붙입니다.
         * @param relativeFolder 가상 상대 폴더(구분자 '/', 끝 '/' 없음. 예: "common/definitions/appearance/presets")
         * @details 찾는 두 형식은 `hasFile` 과 같습니다 — 전체 경로로 담긴 항목, 그리고 도메인 팩(`engine.pack`)에 도메인을 떼고 담긴 항목.
         *          뒤의 것은 질의의 도메인을 다시 붙여 돌려주므로 결과는 그대로 `readFile` 에 넣을 수 있습니다. 중복 제거 · 정렬은 부르는 쪽(`AssetIO::collectAssets`)이 합니다.
         */
        void collectFolderEntries( string_view relativeFolder, vector<string>& outListPath ) const;

        /**
         * @brief 마운트된 팩을 우선순위 순서대로 찾아 파일의 바이너리 데이터를 로드합니다.
         * @param relativePath 가상 상대 경로(예: "maps/0.title.scene.xml")
         * @param range 읽을 구간(전체는 `ByteRange::whole()`, `readAsync` 와 같은 값). 구간만 읽으면 걸친 블록만 읽어 푼다
         * @param outBytes 읽은 데이터 버퍼
         * @param pOutOrigin 실제로 읽은 팩 항목(팩 파일 + @p relativePath, nullptr 가능)
         * @return 파일(구간)을 읽고 무결성 검증에 성공하면 true 입니다. 어느 팩에도 없거나 구간을 읽을 수 없으면 false 입니다.
         */
        [[nodiscard]] bool readFile( string_view relativePath, ByteRange range, vector<uint8>& outBytes, AssetReadOrigin* pOutOrigin = nullptr ) const;

        /**
         * @brief 마운트된 팩에서 텍스트(UTF-8) 파일을 로드합니다.
         * @param relativePath 가상 상대 경로
         * @param outText 읽은 본문
         */
        [[nodiscard]] bool readTextFile( string_view relativePath, string& outText ) const;

        /**
         * @brief 마운트된 팩을 우선순위 순서대로 찾아 그 항목의 @p range 를 @p io 로 비동기로 읽습니다(전체는 `ByteRange::whole()`. `PackReader::readAsync` — 블록 압축은 걸친 블록만 풀고, 저장(Stored) 항목은 구간 그대로 읽는다).
         * @return 건 읽기의 핸들. 어느 팩에도 없거나 구간을 읽을 수 없으면(구간 밖) 아무것도 걸지 않고 `isValid() == false` 인 핸들입니다(@p onComplete 는 불리지 않는다).
         */
        AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, string_view relativePath, ByteRange range, Priority priority, const AssetReadCompleteDelegate& onComplete ) const;
        /** @brief 마운트된 팩을 우선순위 순서대로 찾아 그 항목의 원본 크기를 줍니다(없으면 nullopt — `PackReader::findFileSize`). */
        [[nodiscard]] optional<uint64> findFileSize( string_view relativePath ) const;

        /**
         * @brief DLC 소유권 검증 콜백을 등록합니다. DLC 팩(AppID > 0)은 이것이 없으면 붙지 않는다(`PackManager.NoDLCValidator`).
         */
        void setDLCEntitlementValidator( DLCEntitlementDelegate validator );
        /**
         * @brief 기동 마운트의 DLC 소유 판정을 만듭니다. 전용 서버(@p hostTarget 이 `BuildTarget::Server`)는 설치된 DLC 팩을 모두, 그 밖의 호스트는 @p listOwnedAppID 의 것만 붙인다.
         * @details 전용 서버에는 스토어 계정이 없다. 운영자가 팩 폴더에 둔 DLC 가 그 서버가 내는 콘텐츠다(언리얼 전용 서버도 Paks 폴더의 pak 을 모두 붙이고 권한은 접속한 플레이어마다 본다, 기억에 의존).
         *          shortcut: 접속한 플레이어마다의 소유는 보지 않는다(클라이언트는 제 팩에 없는 DLC 에셋을 읽지 못할 뿐이다), 스토어의 서버 쪽 소유 조회를 붙일 때 접속 승인에 건다 — 클라이언트가 보낸 소유 목록은 믿을 수 없어 대신 쓰지 않는다.
         */
        [[nodiscard]] static DLCEntitlementDelegate makeStartupDLCValidator( BuildTarget hostTarget, vector<uint32> listOwnedAppID );

        /** @brief 콘텐츠 정책을 정합니다. 기동 때 마운트 전에 한 번 정한다(`AssetManager::ContentMount::mountContent`). 만들 때의 값은 빌드 기본값(`kBuildContentSource`)이다. */
        void setContentSource( ContentSource source );
        /** @brief 콘텐츠 정책입니다. */
        ContentSource getContentSource() const;

        /**
         * @brief 마운트된 도메인 팩의 도메인(`engine` · `common` · `game`)을 낮은 우선순위부터 겹침 없이 돌려줍니다. 패치 팩(도메인 없음)은 빠진다.
         * @details 런타임 에셋 색인(`AssetIndex`)이 도메인마다 `<도메인>/assetindex.xml` 을 이 순서로 읽어 합친다 — 뒤(높은 우선순위)의 줄이 이긴다.
         *          그 파일을 패치 팩이 덮었으면 읽기(`readTextFile`)가 패치의 것을 준다.
         */
        vector<string> getMountedDomainsByPriority() const;
        /**
         * @brief 마운트된 패치 팩(도메인 없음 — 패치 사슬 · 모드)마다 팩 루트의 @p fileName 글을 낮은 우선순위부터 @p outListText 에 덧붙입니다. 그 파일이 없는 팩은 건너뛴다.
         * @details 모드 팩이 자기 에셋의 GUID 색인(`assetindex.xml`, 줄은 전체 에셋 id)을 싣는다 — 런타임 색인이 도메인 색인 뒤 층으로 합친다(`AssetManager`).
         *          @p outListSource 에는 그 팩 파일 경로를 같은 순서로 덧붙인다. 읽기가 지면 false 입니다.
         */
        [[nodiscard]] bool collectPatchPackTexts( string_view fileName, vector<string>& outListText, vector<string>& outListSource ) const;

        /**
         * @brief 훑은 팩 폴더 @p scan(`FolderScan::readFolder`)의 .pack 파일을 표준 우선순위로 마운트하고, 패치 목록이 있으면 그 패치를 사슬 순서로 적용합니다.
         * @return 붙은 팩이 없으면, 필수 도메인(`FolderScan::_listRequiredDomain`)이 하나라도 빠지면(대상에 빠진 도메인 이름), 청크 목록을 읽지 못하거나 서명 채널에서
         *         서명이 없거나 틀리면, 패치를 다 적용하지 못하면 오류입니다. 오류면 이 호출이 마운트한 팩을 모두 내리고 팩 폴더 · 청크 목록도 받지 않는다.
         * @details 도메인 폴더의 팩만 마운트한다. `chunks/` 의 팩(씬 청크 · 공유 청크)은 씬을 열 때 `PackChunkLoader` 가 마운트한다.
         *          패치 목록이 가리키는 팩은 기본 팩으로 마운트하지 않는다. 설치된 빌드는 `_installedBuild` 가 밝히고, 거기서 이어지는 패치를
         *          모두 적용한다(`mountPatchChain`). 빌드 기록이 없거나 사슬이 끊기거나 갈리거나 패치 팩이 없으면 실패다.
         */
        [[nodiscard]] expected<void> mountPackFolder( const FolderScan& scan );
        /**
         * @brief `mountPackFolder` 가 받은 청크 목록(도메인 기본 팩마다의 `chunks.packchunks` 항목을 모두 합친 것)입니다. 항목이 없으면 빈 목록이다(미루는 청크가 없다).
         * @details 목록에 든 팩은 기동 때 마운트하지 않았다 — 씬을 열 때 `PackChunkLoader` 가 마운트한다.
         */
        const PackChunkManifest& getChunkManifest() const { return _chunkManifest; }
        /** @brief `mountPackFolder` 가 받은 팩 폴더입니다(아직 받지 않았으면 빈 글). */
        const AbsolutePath& getPacksFolder() const { return _packsFolder; }
        /**
         * @brief @p packPath 가 설치된 팩 폴더의 자리(바로 아래의 패치 팩, 도메인 폴더, `chunks/`)에 있으면 true 입니다. 모드 팩(`Mods/<id>/`)은 false 입니다.
         * @details 신뢰 앵커처럼 설치본에서만 받는 값이 출처를 볼 때 쓴다. 폴더를 더 깊이 둔 팩은 배치에 없는 자리라 받지 않는다.
         */
        [[nodiscard]] bool isInstalledPackPath( const DiskPath& packPath ) const;
        /**
         * @brief 미루는 청크 팩 @p fileName(이름)의 경로(팩 폴더의 `chunks/`)입니다. 콘텐츠 소스(`getFileSource`)가 이 경로로 찾는다.
         *        팩 폴더를 아직 훑지 않았으면 빈 경로다.
         */
        [[nodiscard]] AbsolutePath makeChunkPackPath( string_view fileName ) const { return _packsFolder.join( PackFolderLayout::kChunkFolder ).join( fileName ); }

        /** @brief 팩 파일을 여는 콘텐츠 소스입니다. */
        const IContentFileSource& getFileSource() const { return _fileSource; }

        /**
         * @brief 패치 목록의 서명을 마운트 전에 확인하게 합니다. `mountPackFolder` 보다 먼저, 기동 스레드에서 한 번 부릅니다.
         * @details 설정하면 `mountPatchChain` 이 팩을 하나도 올리기 전에 사슬의 모든 목록에서 서명 · 팩 해시를 확인하고, 서명이 없거나 하나라도 틀리면 실패한다
         *          (이 호출이 올린 기본 팩도 `mountPackFolder` 가 모두 내린다). 설정하지 않으면 서명을 보지 않는다 — 스팀처럼 스토어가 무결성을 맡는 채널의 기본이다.
         *          @p trust 의 제공자가 내려가면(`INetSecurityProvider::retire`) 서명한 팩의 읽기와 새 패치 마운트는 오류로 진다. 제공자가 없는 설정은 형식이 만들 수 없다(`PackPatchTrust` 는 제공자를 참조로 받는다).
         */
        [[nodiscard]] bool setPatchTrust( const PackPatchTrust& trust );

    private:
        /**
         * @brief 사슬 순서 @p listOrder 의 패치 목록마다 서명을 확인하고 마운트할 신뢰(@p outListTrust, 순서대로)를 줍니다. 신뢰 설정이 없으면 빈 목록으로 true 입니다.
         * @details 팩 바이트는 읽지 않는다 — 리더가 여는 핸들로 색인 요약을 견주고 읽을 때 블록마다 견준다(확인한 핸들이 곧 읽는 핸들이라 틈이 없다).
         */
        [[nodiscard]] bool verifyPatchSignatures( const vector<PackPatchManifest>& listManifest, const vector<size_t>& listOrder, vector<PackIndexTrust>& outListTrust ) const;
        /** @brief 제공자가 내려간 뒤 서명한 팩의 리더가 쥔 포인터를 비웁니다(`PatchTrustWatch` 가 신뢰를 닫은 다음 부른다). */
        void releaseDigestProviders();
        /**
         * @brief @p scan 의 설치된 빌드부터 이어지는 순서로 그 패치 목록의 패치를 높은 우선순위에 마운트합니다.
         * @param listMountedPath 마운트한 패치 팩 경로를 뒤에 덧붙입니다(실패했을 때 호출자가 내린다).
         */
        [[nodiscard]] bool mountPatchChain( const FolderScan& scan, vector<DiskPath>& listMountedPath );
        /**
         * @brief @p listMountedPath 의 팩이 든 청크 목록 항목(`PackChunkManifest::kEntryName`)을 모두 합쳐 @p outManifest 에 담습니다.
         * @details 신뢰 설정이 있으면 항목 바이트를 같은 팩의 분리 서명 항목(`kSignatureEntryName`)으로 확인한 뒤에야 읽는다. 기본 팩은 서명하지 않으므로
         *          목록의 무결성은 이 서명 하나다. 서명 없는 목록이 청크의 색인 요약을 정하면 바꾼 청크를 그대로 마운트한다.
         *          패치 팩을 얹기 전에 부른다(패치는 목록을 바꾸지 않는다).
         * @return 읽지 못했거나, 서명이 없거나 틀리거나, 제공자가 내려갔거나, 같은 청크 · 씬이 두 목록에 있으면 이유를 남기고 false 입니다.
         */
        [[nodiscard]] bool readChunkManifests( const vector<DiskPath>& listMountedPath, PackChunkManifest& outManifest ) const;
        /**
         * @brief 이미 마운트된 같은 도메인의 형제 팩(나눈 팩 · 청크 — 패치가 아니다) 가운데 @p listPathHash 의 항목을 가진 것이 있으면 그 팩 경로와 해시를 담고 true 입니다.
         * @details 붙이기와 같은 잠금 안에서 부른다(검사와 붙이기 사이의 틈이 없다). 같은 파일을 다시 붙이는 것(@p packPath 와 같은 경로)은 형제가 아니다.
         *          잠금 순서는 관리자 → 리더다(`findReaderWithFile` 과 같다). 로그는 부르는 쪽이 잠금을 놓은 뒤 쓴다.
         */
        [[nodiscard]] bool tryGetSiblingOverlapLocked( const DiskPath& packPath, const string& mountDomain, const vector<uint64>& listPathHash, DiskPath& outSiblingPath, uint64& outPathHash ) const
            SW_REQUIRES_LOCK( _vfsMutex );
        /** @brief 팩을 열어 지움 목록 해시(@p listRemovedPathHash, 정렬됨)와 함께 마운트합니다. `mountPack` 과 `mountPatchPack` 의 본문입니다. */
        [[nodiscard]] bool mountReader( const DiskPath& packFilePath, int32 priority, vector<uint64> listRemovedPathHash, bool bPatch, const PackIndexTrust* pTrust );
        /**
         * @brief 경로를 가진 팩의 리더를 잠금 안에서 찾아 사본을 돌려줍니다. 읽기는 부르는 쪽이 잠금 밖에서 합니다 — 한 팩의 읽기가 다른 팩
         *        · 다른 스레드의 읽기를 줄 세우지 않는다.
         * @param outPathHash 그 팩 안에서 찾은 해시(전체 경로 또는 도메인을 뗀 경로)
         * @param outPathInPack 그 팩 안의 경로(사본 - 도메인 없는 키는 찾는 동안 만든 전체 키에서 나온다)
         */
        shared_ptr<PackReader> findReaderWithFile( string_view relativePath, uint64& outPathHash, string& outPathInPack ) const;
        /** @brief 목록이 바뀐 뒤 패치 팩 수(`_patchPackCount`)를 다시 셉니다. 목록을 바꾸는 곳마다 잠금 안에서 부른다. */
        void refreshPatchPackCount() SW_REQUIRES_LOCK( _vfsMutex );
        /**
         * @brief .pack 파일을 VFS 에 마운트합니다.
         * @param packFilePath .pack 파일의 실제 경로
         * @param priority 우선순위 가중치(높을수록 먼저 찾습니다). 0 이하면 팩 헤더의 마운트 우선순위(쿠커가 설정의 검색 차례로 적는다 — `AssetSearchOrder`)입니다. 파일 이름 · 도메인 이름은 보지 않는다
         * @return 마운트에 성공하면 true 입니다(DLC 를 소유하지 않았으면 false).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool mountPack( const DiskPath& packFilePath, int32 priority = 0 );

    private:
        /**
         * @class PatchTrustWatch
         * @brief 패치 서명 신뢰와, 그 제공자가 내려가기 전에 받는 알림 하나입니다. 기동 스레드가 쓰고 청크 마운트(작업 스레드) · 제공자 알림이 읽고 써서 제 잠금으로 지킨다.
         * @details 잠금 순서: 제공자의 방송(`retire`, 잠금 없음) → `_vfsMutex` → 이 잠금 → 구독 제어 블록의 스핀 잠금(끝 잠금). 방송을 기다리는 길이 없다.
         */
        class PatchTrustWatch
        {
        public:
            /** @brief 지금의 신뢰입니다. 쓰는 쪽은 사본으로 본다. */
            struct State
            {
                optional<PackPatchTrust> _trust{};              ///< nullopt 면 서명을 보지 않는다
                uint8                    _bRetired{ SW_FALSE }; ///< 서명을 보는 채널의 제공자가 내려갔다 — 더는 확인할 수 없다
            };

            /** @param onRetired 신뢰를 닫은 뒤 잠금 밖에서 부릅니다. */
            explicit PatchTrustWatch( Delegate<void()> onRetired );
            PatchTrustWatch( const PatchTrustWatch& )            = delete;
            PatchTrustWatch& operator=( const PatchTrustWatch& ) = delete;

            [[nodiscard]] State getState() const;
            /** @brief @p trust 를 받고 그 제공자를 따릅니다. 다른 제공자를 따르고 있으면 오류를 남기고 false 입니다. */
            [[nodiscard]] bool setTrust( const PackPatchTrust& trust );
            /**
             * @brief 제공자 @p provider 가 내려가기 전에 알림을 받게 구독합니다. 이미 그 제공자를 구독했으면 아무 일도 없습니다.
             * @return 다른 제공자를 구독하고 있거나(알림을 하나만 받는다) 신뢰의 제공자가 이미 내려갔으면 오류를 남기고 false 입니다.
             * @details 제공자의 알림 목록(`MulticastDelegate`)은 잠금이 없어 새 구독은 제공자를 내리는 스레드(기동 스레드)에서만 한다.
             */
            [[nodiscard]] bool follow( INetSecurityProvider& provider );
            /** @brief @p provider 를 지금 따르고 있으면 true 입니다. 리더를 목록에 올리기 직전에 `_vfsMutex` 안에서 묻는다 — 그 뒤에 내려가면 `onRetired` 가 목록에서 그 리더를 본다. */
            [[nodiscard]] bool isFollowing( const INetSecurityProvider& provider ) const;

        private:
            /** @brief 구독하거나 이미 구독한 것을 확인합니다. 다른 제공자를 따르고 있으면 false 입니다. */
            [[nodiscard]] bool followLocked( INetSecurityProvider& provider ) SW_REQUIRES_LOCK( _mutex );
            /** @brief 제공자가 내려갑니다 — 신뢰를 닫고 `_onRetired` 를 부릅니다. */
            void onProviderRetiring();

        private:
            const Delegate<void()>                   _onRetired;
            mutable mutex                            _mutex;
            State _state                             SW_GUARDED_BY( _mutex );
            Subscription _retiring                   SW_GUARDED_BY( _mutex ); ///< 제공자가 내려가기 전의 알림(`onProviderRetiring`)
            INetSecurityProvider* _pFollowedProvider SW_GUARDED_BY( _mutex ); ///< `_retiring` 이 구독한 제공자. 내려가면 null
        };

        const IContentFileSource& _fileSource; ///< 팩 파일을 여는 소스(호스트 · 테스트가 소유한다)
        PROPERTY( NoSave )
        mutable mutex _vfsMutex;
        PROPERTY( NoSave )
        vector<MountedPack> _listMountedPack SW_GUARDED_BY( _vfsMutex );
        DLCEntitlementDelegate _dlcValidator SW_GUARDED_BY( _vfsMutex ); ///< 청크 마운트(작업 스레드)가 읽으므로 잠금 안에서 사본을 떠 잠금 밖에서 부른다
        atomic<ContentSource>                _contentSource;             ///< 기동 때 정하고 로드 스레드가 잠금 없이 읽는다 — 원자값
        atomic<uint32>                       _patchPackCount;            ///< 도메인 없는 팩 수(`hasPatchFile` 이 모든 에셋 읽기에서 잠금 없이 0 을 본다). 목록을 바꿀 때 잠금 안에서 다시 센다
        PatchTrustWatch                      _patchTrust;
        PackChunkManifest                    _chunkManifest; ///< 기동 스레드가 `mountPackFolder` 에서 한 번 받는다 — 그 뒤로는 읽기만 한다
        AbsolutePath                         _packsFolder;   ///< 같다. 받는 청크(`PackChunkLoader`)가 이 폴더에 쓰므로 쓰기 형식이다

        SW_SUBSYSTEM_SLOT( PackManager, Optional, HostOnly );
    };
} // namespace sw
