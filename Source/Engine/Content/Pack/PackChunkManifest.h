/**
 * @file PackChunkManifest.h
 * @brief 팩 폴더의 하위 폴더 배치와, 미뤄 마운트하는 청크의 목록(도메인 기본 팩 안의 항목 `chunks.packchunks`)입니다 — 청크마다 팩 파일, 씬마다 그 씬을 열기 전에 마운트할 청크.
 * @details 언리얼 청크 pak(ChunkID 별 `pakchunkN`)과 유니티 Addressables(그룹 번들 + 카탈로그)의 자리다. 쿠커(`PackCooker`)가 도메인 기본 팩에 담고,
 *          런타임은 기동 때 `chunks/` 폴더의 팩을 마운트하지 않고(`PackManager::mountPackFolder`) 씬을 열 때 그 씬의 청크만 마운트한다(`PackChunkLoader`).
 *          도메인 폴더의 팩(엔진 · 공용 · 첫 씬이 닿는 기본 청크, 이름 붙은 패턴 청크)은 기동 필수다. 데스크톱 · Android · 웹이 같은 배치를 쓴다.
 *          id 는 정규화한 에셋 id(소문자 · `/`)다. 목록은 이름 · id 순으로 정렬해 쓴다(같은 쿠킹이면 같은 바이트).
 *          목록은 팩 도메인마다 하나이고 그 도메인의 청크(이름이 `<도메인 줄기>.<청크>`, 예: `game_hub.scene_hub_alpha`)와 그 도메인의 씬만 담는다. 씬은 다른 도메인의
 *          청크(`common.shared`)를 가리킬 수 있어 런타임은 마운트한 도메인 팩의 목록을 모두 합친다(`merge`).
 *          기본 팩은 서명하지 않으므로(색인 요약을 아는 쪽이 없다) 서명 채널은 옆 항목 `chunks.packchunks.sig`(목록 바이트의 ES256)로 확인한다.
 */
#pragma once
#include "Core/Algorithm/CompareUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Content/Pack/PackHeader.h"

namespace sw
{
    class INetSecurityProvider;

    /**
     * @struct PackFolderLayout
     * @brief 배포 팩 폴더(`ProcessRoots::_packs`)의 하위 폴더 배치입니다. 쿠커 · 런타임 · 패치 만들기가 함께 보고, 파이썬 `pack_files.py` 가 같은 이름을 씁니다.
     * @details 도메인 팩은 도메인 첫 마디의 폴더(`engine/` · `common/` · `game/` · `dlc/` · 자동화를 담는 쿠킹의 `dev/`)에, 미루는 청크 팩은 `chunks/` 에 둔다. 패치 팩 · 패치 목록 · 빌드 기록은
     *          빌드 전체의 것이라 팩 폴더 바로 아래다. 폴더는 한 겹이고 이름이 정해져 있다 — Android AAsset 은 하위 폴더를 나열하지 못한다.
     *          언리얼 `Content/Paks` 아래의 플러그인별 · 청크별 컨테이너 자리다.
     */
    struct PackFolderLayout
    {
        static constexpr const utf8* kChunkFolder        = "chunks";
        static constexpr const utf8* kArrDomainFolder[5] = { constant::path::kEnginePack, constant::path::kCommonPack, constant::path::kGamePack, "dlc", constant::path::kDevelopmentPack };

        /** @brief 도메인(`game/hub`)의 팩이 놓이는 하위 폴더(첫 마디 `game`)입니다. */
        static string_view findDomainFolder( string_view domain ) { return domain.substr( 0, domain.find( '/' ) ); }
    };

    /**
     * @brief 청크를 이루는 팩 파일 하나와 그 파일의 크기 · SHA-256(파일 전체, `PackReader::tryComputeDigest`) · 색인 구역의 SHA-256(`PackReader::tryComputeIndexDigest`)입니다.
     * @details 받아 오는 청크(웹)는 받은 바이트를 크기 · 파일 SHA-256 과 견준 뒤에만 쓴다. 팩 안 CRC 는 팩이 스스로 적은 값이라 바뀐 청크를 잡지 못하고,
     *          FNV 같은 비암호 해시는 같은 값의 다른 바이트를 만들 수 있다(유니티 Addressables 카탈로그가 번들 해시를 드는 자리).
     *          서명 채널은 마운트도 색인 요약으로 연다(`PackManager::mountChunkPack`). 리더가 여는 핸들로 색인을 견주고 읽을 때 블록마다 견주므로, 디스크에 있던 청크(데스크톱 · Android)도
     *          받은 뒤 바뀐 청크도 막는다. 파일 SHA-256 은 받기의 무결성에만 쓴다.
     */
    struct SW_API PackChunkPackFile
    {
        string     _fileName;
        uint64     _sizeBytes{ 0 };
        PackDigest _sha256{};
        PackDigest _indexSHA256{};

        /** @brief 받은 바이트가 이 팩인지(크기와 SHA-256 이 같은지) 봅니다. 다르거나 요약을 세지 못하면 이유를 남기고 false 입니다(@p sourceName 은 로그에 적을 출처). */
        [[nodiscard]] bool matchesBytes( INetSecurityProvider& provider, const uint8* pData, uint64 size, string_view sourceName ) const;
    };

    /** @brief 청크 하나와 그 청크를 이루는 팩 파일(팩 폴더 안, 도메인마다 하나 이상)입니다. */
    struct PackChunkFiles
    {
        string                    _name;
        vector<PackChunkPackFile> _listPack;
    };

    /** @brief 씬 하나와 그 씬을 열기 전에 마운트할 청크 이름(기동 필수 청크는 적지 않는다)입니다. */
    struct PackSceneEntry
    {
        string         _sceneID;
        vector<string> _listChunk;
    };

    /**
     * @struct PackChunkManifest
     * @brief 파일 머리말 참고.
     */
    struct SW_API PackChunkManifest
    {
        using ChunkSet = set<PackChunkFiles, Ascending<&PackChunkFiles::_name>>;    ///< 이름 글만으로도 찾는다(`find( string_view )`)
        using SceneSet = set<PackSceneEntry, Ascending<&PackSceneEntry::_sceneID>>; ///< id 글만으로도 찾는다

        /** @brief 목록 바이트 형식입니다. 판이 다른 목록은 다시 쿠킹하라는 오류로 거절한다. */
        static constexpr FormatDesc kFormat{ "SWPC" };
        /** @brief 도메인 기본 팩 안의 목록 항목 경로(도메인 기준)입니다. */
        static constexpr string_view kEntryName = "chunks.packchunks";
        /**
         * @brief 목록 항목 옆의 분리 서명 항목입니다(목록 항목 바이트 그대로의 ES256 서명을 소문자 16 진으로 담는다).
         * @details 목록 안에 서명을 넣으면 서명할 바이트를 다시 정해야 한다. 바이트 그대로에 거는 분리 서명은 쓴 바이트와 확인하는 바이트가 같다(언리얼 pak 의 `.sig` 자리).
         *          신뢰 키가 설정된 채널에서는 서명이 없거나 틀린 목록을 거절한다(`PackManager::mountPackFolder`).
         */
        static constexpr string_view kSignatureEntryName = "chunks.packchunks.sig";

        /** @brief 목록을 바이트로 씁니다(`kFormat` 머리 + 청크 · 씬, 이름 · id 순이라 같은 목록이면 같은 바이트). */
        void makeBytes( vector<uint8>& outBytes ) const;
        /**
         * @brief `makeBytes` 가 쓴 바이트를 읽습니다. 지역 목록에 읽고 다 맞을 때만 이 목록을 바꿉니다.
         * @return 머리 · 판이 다르거나, 바이트가 모자라거나 남거나, 팩 이름이 폴더를 벗어나거나, 팩 없는 청크 · 겹친 청크 · 겹친 씬이 있으면 이유를 남기고 false 입니다.
         */
        [[nodiscard]] bool readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel );

        /**
         * @brief 청크 하나를 이름순 자리에 넣습니다.
         * @return 같은 이름의 청크가 이미 있으면 오류를 남기고 false 입니다(어느 팩 목록이 맞는지 정할 수 없다). @p sourceName 은 오류에 적을 이름이다.
         */
        [[nodiscard]] bool addChunk( PackChunkFiles files, string_view sourceName );
        /** @brief 씬 하나를 id(정규화한다) 순 자리에 넣습니다. 같은 씬이 이미 있으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool addScene( PackSceneEntry entry, string_view sourceName );
        /** @brief 청크들입니다(이름순, 같은 이름 없음). */
        const ChunkSet& getChunks() const { return _uniqueChunk; }
        /** @brief 씬들입니다(id 순, 같은 id 없음). */
        const SceneSet& getScenes() const { return _uniqueScene; }

        /** @brief 도메인(`game/hub`)의 줄기(`game_hub` — 팩 파일 이름과 같은 납작한 이름)입니다. */
        static string makeDomainStem( string_view domain );
        /**
         * @brief 다른 도메인의 목록 @p other 를 정렬 병합합니다.
         * @return 같은 청크 이름 · 같은 씬이 두 목록에 있으면(같은 도메인을 두 파일이 적었다) 오류를 남기고 false 이며 이 목록은 그대로다.
         */
        [[nodiscard]] bool merge( const PackChunkManifest& other, string_view sourceName );

        /** @brief @p packFileName(파일 이름, 대소문자 무시)인 청크 팩입니다. 어느 청크의 팩도 아니면 nullptr 입니다. */
        [[nodiscard]] const PackChunkPackFile* findPackFile( string_view packFileName ) const;
        /**
         * @brief 씬 @p sceneID(에셋 id — 정규화한다)를 열기 전에 마운트할 팩 파일을 @p outListPack 뒤에 덧붙입니다. 목록에 없는 씬은 덧붙일 것이 없다.
         * @return 씬이 합친 목록에 없는 청크를 가리키면(그 청크의 도메인을 다른 쿠킹이 다시 구웠다) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool appendScenePackFiles( string_view sceneID, vector<PackChunkPackFile>& outListPack ) const;

    private:
        // 겹친 이름은 넣는 길(`addChunk` · `addScene` · `merge`)이 오류로 거절한다. 같은 이름 둘 가운데 하나를 조용히 고르는 일이 없다.
        ChunkSet _uniqueChunk;
        SceneSet _uniqueScene;
    };
} // namespace sw
