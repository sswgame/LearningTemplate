/**
 * @file PackManifestXML.h
 * @brief 팩 폴더의 목록 파일(청크 목록 `packchunks.<도메인>.xml` · 패치 목록 `*.packpatch.xml` · 빌드 기록 `*.packbuild.xml`)을 XML 로 읽고 쓰고, 팩 폴더를 훑어 그 목록을 읽습니다.
 * @details 목록의 값 형식과 규칙(합치기 · 사슬 순서 · 서명)은 콘텐츠 층(`PackChunkManifest.h` · `PackPatchManifest.h`)에 두고, 이 파일은 글 형식만 맡는다.
 *          팩 매니저는 읽은 값(`PackFolderScan`)만 받아 마운트한다(`PackManager::mountPackFolder`). 언리얼도 pak 마운트(`FPakPlatformFile`)와
 *          청크 · 패치 목록 읽기(쿠커 · ChunkDownloader)가 다른 모듈이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Engine/Content/Pack/PackManager.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 청크 목록의 `<Pack size sha256 index>팩 파일 이름</Pack>` 칸입니다.
     * @details 크기는 XML 숫자 속성이 32 비트까지라 글로 받는다. 세 값의 형식 · 빠짐은 `PackManifestXML::parse` 가 한 오류(`PackChunkManifest.PackSizeHash`)로 본다.
     */
    REFLECT()
    struct SW_API PackChunkPackParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _size{};
        PROPERTY()
        string _sha256{};
        PROPERTY()
        string _index{};
    };

    /** @brief 청크 목록의 `<Chunk name>` 입니다. 자식은 `<Pack>` 뿐이고 줄마다 `PackManifestXML::parse` 가 읽는다. */
    REFLECT()
    struct SW_API PackChunkParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY( HandRead, Name = "Pack" )
        vector<PackChunkPackParams> _listPack{};
    };

    /** @brief 청크 목록의 `<Scene id>` 입니다. 자식 `<Chunk>` 는 청크 이름 글이다. */
    REFLECT()
    struct SW_API PackSceneParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _id{};
        PROPERTY( HandRead, Name = "Chunk" )
        vector<string> _listChunk{};
    };

    /** @brief 청크 목록 루트 `<PackChunks>` 의 모양입니다. 받는 자식(`Chunk` · `Scene`)을 칸으로 선언해 모르는 원소를 오류로 만든다. */
    REFLECT()
    struct SW_API PackChunkListShape
    {
        REFLECT_BODY();

        PROPERTY( HandRead, Name = "Chunk" )
        vector<PackChunkParams> _listChunk{};
        PROPERTY( HandRead, Name = "Scene" )
        vector<PackSceneParams> _listScene{};
    };

    /** @brief 패치 목록의 `<Removed path>` · 빌드 기록의 `<Entry path hash>` 입니다(`hash` 는 기록에만 — 16 진 16 자). */
    REFLECT()
    struct SW_API PackPathFields
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _path{};
        PROPERTY()
        string _hash{};
    };

    /** @brief 패치 목록 루트(`<PackPatch from to pack [indexSHA256 signature]>`)의 칸입니다. 해시와 서명은 함께 있거나 함께 없다(`PackManifestXML::parse` 가 본다). */
    REFLECT()
    struct SW_API PackPatchManifestParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _from{};
        PROPERTY( Required )
        string _to{};
        PROPERTY( Required )
        string _pack{};
        PROPERTY()
        string _indexSHA256{};
        PROPERTY()
        string _signature{};
        PROPERTY( HandRead, Name = "Removed" )
        vector<PackPathFields> _listRemoved{};
    };

    /**
     * @brief 빌드 기록 루트(`<PackBuild patching [build]>`)의 칸입니다. `none` 은 번호 · 내용 목록을 갖지 않는다.
     * @details `patching` 의 철자(`chain` · `none`)는 설치된 게임과 지난 릴리스의 패치 빌더가 읽는 바깥 계약이라 열거자 이름으로 바꾸지 않는다. 글로 받아 `PackManifestXML::parse` 가 푼다.
     */
    REFLECT()
    struct SW_API PackBuildRecordParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _patching{};
        PROPERTY()
        string _build{};
        PROPERTY( HandRead, Name = "Entry" )
        vector<PackPathFields> _listEntry{};
    };
} // namespace sw

namespace sw
{
    /** @brief 팩 목록 파일의 XML 형식입니다. 상태가 없습니다. */
    struct SW_API PackManifestXML
    {
        /** @brief 청크 목록 글을 읽습니다. 형식이 틀렸거나 팩 이름이 폴더를 벗어나거나 팩 없는 청크가 있으면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool parse( string_view xmlText, string_view sourceName, PackChunkManifest& outManifest );
        /**
         * @brief 패치 목록 글을 읽습니다. `from` · `to` · `pack` 은 필수이고 `from` 과 `to` 가 같으면 거절합니다. `Removed` 의 `path` 도 필수입니다.
         * @param sourceName 오류에 적을 이름(파일 경로)입니다.
         */
        [[nodiscard]] static bool parse( string_view xmlText, string_view sourceName, PackPatchManifest& outManifest );
        /** @brief 빌드 기록 글을 읽습니다. `patching` 은 필수이고, `chain` 이면 `build` · `Entry` 의 `path` · `hash`(16 자리 16 진수)가 필수이며 같은 경로가 두 번이면 거절합니다. */
        [[nodiscard]] static bool parse( string_view xmlText, string_view sourceName, PackBuildRecord& outRecord );

        /** @brief 청크 목록 글을 만듭니다(목록은 이미 정렬돼 있어야 한다. 쿠커가 정렬해 넘긴다). */
        static string makeText( const PackChunkManifest& manifest );
        /** @brief 패치 목록 글을 만듭니다(`parse` 가 다시 읽는 형식). */
        static string makeText( const PackPatchManifest& manifest );
        /** @brief 빌드 기록 글을 만듭니다(경로 사전순, `parse` 가 다시 읽는 형식). */
        static string makeText( const PackBuildRecord& record );

        /**
         * @brief 팩 폴더 @p packsFolder 의 파일을 모두 모으고 청크 목록 · 패치 목록을 읽습니다. 패치 목록이 있으면 설치된 빌드의 기록(`PackBuildRecord::kFileName`)도 읽습니다.
         * @details 파일은 콘텐츠 소스(`IContentFileSource::getCurrent`)로 읽는다. 디스크에 없는 메모리 팩(웹이 내려받은 팩)도 같은 길이다.
         *          빌드 기록 파일이 없으면 비워 두고 true 다. 기본 팩을 마운트한 뒤 패치를 얹을 때 마운트가 오류로 멈춘다.
         *          @p pTrust 가 있으면(서명 채널) 청크 목록마다 옆의 분리 서명(`PackChunkManifest::kSignatureSuffix`)을 읽은 바이트 그대로 확인한 뒤에야 읽는다. 패치 목록의 서명은 마운트가 본다.
         * @return 폴더가 없거나 비었거나, 목록을 다 훑지 못했거나, 목록 · 기록 하나라도 읽지 못하거나, 서명 채널에서 청크 목록의 서명이 없거나 틀리면 false 입니다(이유는 로그로 남긴다).
         *         그러면 팩을 하나도 마운트하지 않는다.
         */
        [[nodiscard]] static bool readFolder( const AbsolutePath& packsFolder, const PackPatchTrust* pTrust, PackFolderScan& outScan );
    };
} // namespace sw
