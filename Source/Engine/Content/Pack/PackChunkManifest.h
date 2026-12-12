/**
 * @file PackChunkManifest.h
 * @brief 미뤄 마운트하는 청크의 목록(도메인마다 `packchunks.<도메인>.xml`)입니다 — 청크마다 팩 파일, 씬마다 그 씬을 열기 전에 마운트할 청크.
 * @details 언리얼 청크 pak(ChunkID 별 `pakchunkN`)과 유니티 Addressables(그룹 번들 + 카탈로그)의 자리다. 쿠커(`PackCooker`)가 팩 폴더에 쓰고,
 *          런타임은 기동 때 목록에 든 팩을 마운트하지 않고(`PackManager::mountPackFolder`) 씬을 열 때 그 씬의 청크만 마운트한다(`PackChunkLoader`).
 *          목록에 없는 팩(엔진 · 공용 · 첫 씬이 닿는 기본 청크, 이름 붙은 패턴 청크)은 기동 필수다. 데스크톱 · Android · 웹이 같은 파일을 쓴다(한 형식).
 *          id 는 정규화한 에셋 id(소문자 · `/`)다. 목록은 이름 · id 순으로 정렬해 쓴다(같은 쿠킹이면 같은 바이트).
 *          파일은 팩 도메인마다 하나이고 그 도메인의 청크(이름이 `<도메인 줄기>.<청크>`, 예: `game_hub.scene_hub_alpha`)와 그 도메인의 씬만 담는다. 한 게임만 구운 쿠킹이
 *          다른 게임의 목록을 덮지 않는다(팩 파일과 같은 단위). 씬은 다른 도메인의 청크(`common.shared`)를 가리킬 수 있어 런타임은 폴더의 목록을 모두 합친다(`merge`).
 *          XML 읽기 · 쓰기는 직렬화 층의 `PackManifestXML` 이 맡는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Content/Pack/PackHeader.h"

namespace sw
{
    class INetSecurityProvider;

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

        /** @brief 이름 순 비교자입니다. 이름 글만으로도 찾는다(`set::find( string_view )`). */
        struct NameLess
        {
            using is_transparent = void;
            bool operator()( const PackChunkFiles& left, const PackChunkFiles& right ) const { return left._name < right._name; }
            bool operator()( const PackChunkFiles& left, string_view right ) const { return string_view{ left._name } < right; }
            bool operator()( string_view left, const PackChunkFiles& right ) const { return left < string_view{ right._name }; }
        };
    };

    /** @brief 씬 하나와 그 씬을 열기 전에 마운트할 청크 이름(기동 필수 청크는 적지 않는다)입니다. */
    struct PackSceneEntry
    {
        string         _sceneID;
        vector<string> _listChunk;

        /** @brief 씬 id 순 비교자입니다. id 글만으로도 찾는다. */
        struct IDLess
        {
            using is_transparent = void;
            bool operator()( const PackSceneEntry& left, const PackSceneEntry& right ) const { return left._sceneID < right._sceneID; }
            bool operator()( const PackSceneEntry& left, string_view right ) const { return string_view{ left._sceneID } < right; }
            bool operator()( string_view left, const PackSceneEntry& right ) const { return left < string_view{ right._sceneID }; }
        };
    };

    /**
     * @struct PackChunkManifest
     * @brief 파일 머리말 참고.
     */
    struct SW_API PackChunkManifest
    {
        using ChunkSet = set<PackChunkFiles, PackChunkFiles::NameLess>;
        using SceneSet = set<PackSceneEntry, PackSceneEntry::IDLess>;

        /** @brief 목록 파일 이름의 앞뒤입니다(`packchunks.<도메인 줄기>.xml`). */
        static constexpr string_view kFilePrefix = "packchunks.";
        static constexpr string_view kFileSuffix = ".xml";
        /**
         * @brief 목록 옆에 두는 분리 서명 파일의 꼬리입니다(`packchunks.<줄기>.xml.sig`, 목록 파일 바이트 그대로의 ES256 서명을 소문자 16 진으로 담는다).
         * @details 목록 안에 서명을 넣으면 서명할 바이트를 다시 정해야 한다. 파일 바이트 그대로에 거는 분리 서명은 쓴 바이트와 확인하는 바이트가 같다(언리얼 pak 의 `.sig` 자리).
         *          신뢰 키가 설정된 채널에서는 서명이 없거나 틀린 목록을 거절한다(`PackManifestXML::readFolder`).
         */
        static constexpr string_view kSignatureSuffix = ".sig";

        /**
         * @brief 청크 하나를 이름순 자리에 넣습니다.
         * @return 같은 이름의 청크가 이미 있으면 오류를 남기고 false 입니다(어느 팩 목록이 맞는지 정할 수 없다). @p sourceName 은 오류에 적을 이름이다.
         */
        [[nodiscard]] bool addChunk( PackChunkFiles files, string_view sourceName );
        /** @brief 씬 하나를 id(정규화한다) 순 자리에 넣습니다. 같은 씬이 이미 있으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool addScene( PackSceneEntry entry, string_view sourceName );
        /** @brief 청크들입니다(이름순, 같은 이름 없음). */
        const ChunkSet& getChunks() const { return _setChunk; }
        /** @brief 씬들입니다(id 순, 같은 id 없음). */
        const SceneSet& getScenes() const { return _setScene; }

        /** @brief 도메인(`game/hub`)의 줄기(`game_hub` — 팩 파일 이름과 같은 납작한 이름)입니다. */
        static string makeDomainStem( string_view domain );
        /** @brief 도메인의 목록 파일 이름(`packchunks.game_hub.xml`)입니다. */
        static string makeFileName( string_view domain );
        /** @brief @p fileName 이 목록 파일 이름(`packchunks.<줄기>.xml`, 대소문자 무시)이면 true 입니다. */
        [[nodiscard]] static bool isFileName( string_view fileName );
        /**
         * @brief 다른 도메인의 목록 @p other 를 정렬 병합합니다.
         * @return 같은 청크 이름 · 같은 씬이 두 목록에 있으면(같은 도메인을 두 파일이 적었다) 오류를 남기고 false 이며 이 목록은 그대로다.
         */
        [[nodiscard]] bool merge( const PackChunkManifest& other, string_view sourceName );

        /** @brief @p packFileName(파일 이름, 대소문자 무시)인 청크 팩입니다. 어느 청크의 팩도 아니면 nullptr 입니다. */
        [[nodiscard]] const PackChunkPackFile* findPackFile( string_view packFileName ) const;
        /** @brief @p packFileName(파일 이름, 대소문자 무시)이 어느 청크의 팩이면 true 입니다 — 기동 때 마운트하지 않는다. */
        [[nodiscard]] bool isDeferredPack( string_view packFileName ) const { return findPackFile( packFileName ) != nullptr; }
        /**
         * @brief 씬 @p sceneID(에셋 id — 정규화한다)를 열기 전에 마운트할 팩 파일을 @p outListPack 뒤에 덧붙입니다. 목록에 없는 씬은 덧붙일 것이 없다.
         * @return 씬이 합친 목록에 없는 청크를 가리키면(그 청크의 도메인을 다른 쿠킹이 다시 구웠다) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool appendScenePackFiles( string_view sceneID, vector<PackChunkPackFile>& outListPack ) const;

    private:
        // 겹친 이름은 넣는 길(`addChunk` · `addScene` · `merge`)이 오류로 거절한다. 같은 이름 둘 가운데 하나를 조용히 고르는 일이 없다.
        ChunkSet _setChunk;
        SceneSet _setScene;
    };
} // namespace sw
