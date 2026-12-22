/**
 * @file ModPackBuilder.h
 * @brief 소스 모드 폴더(`<모드>/content/`, 에셋 경로 그대로의 낱개 파일)를 모드 팩(도메인 없는 패치 팩)으로 묶습니다. 모드 제작 도구와 개발 실행이 같이 쓴다.
 * @details 팩 바이트는 쿠커와 같은 쓰는 곳 하나(`PackStreamWriter`)가 만든다. 묶은 팩도 마운트 전에 같은 검사(`ModSession`)를 지난다 — 여기서는 경로 꼴과 크기 한계만 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

namespace sw
{
    struct AssetPackIndex;
    struct MaterialTagIndex;
    struct ModSupportSettings;
    struct PackStorageSettings;

    /**
     * @struct ModPackBuilder
     * @brief 소스 폴더를 모드 팩 하나로 씁니다.
     */
    struct SW_KIT_API ModPackBuilder
    {
        /** @brief 소스 모드의 낱개 파일 폴더 이름입니다(`<모드 폴더>/content/`). */
        static constexpr const utf8* kSourceFolderName = "content";
        /** @brief 묶은 모드 팩의 파일 이름입니다(`<모드 폴더>/content.pack`). */
        static constexpr const utf8* kPackFileName = "content.pack";

        /**
         * @brief @p contentFolder 아래 파일 모두를 그 상대 경로(에셋 id)로 담아 @p packPath 에 씁니다.
         * @return 폴더를 못 읽거나, 상대 경로가 정규형(소문자 · `/`)이 아니거나, 파일 수 · 파일 크기가 @p settings 의 한계를 넘거나, 쓰기가 실패하면(저장 방식은 쿠커와 같은 @p storage) 이유를 오류로 남기고 false 입니다.
         */
        [[nodiscard]] static bool buildFromFolder( const AbsolutePath& contentFolder, const AbsolutePath& packPath, const ModSupportSettings& settings, const PackStorageSettings& storage );

    private:
        /**
         * @brief 모드 파일 하나(@p relativePath, 바이트 @p bytes)의 정체성을 팩 색인 @p inoutIndex 에 더합니다 — 정체성을 드는 것은 곁의 `.meta` 파일뿐이다.
         * @details 팩 루트의 `assetindex.xml` 로 실려 런타임 색인이 도메인 색인 뒤 층으로 합친다 — 모드가 새로 더한 에셋도 GUID 참조로 풀린다. 정체성이 없는 파일과
         *          `mods/` 밖의 덮어쓰기 파일(기본 GUID 를 지닌다)은 건너뛴다.
         */
        static void addIdentity( const string& relativePath, const vector<uint8>& bytes, AssetPackIndex& inoutIndex );
        /**
         * @brief 모드 머티리얼(@p relativePath 가 `.material`, 디스크 파일 @p sourcePath)의 태그 줄을 @p inoutIndex 에 더합니다. 머티리얼이 아니면 할 일이 없다.
         * @details 팩 루트의 `materialindex.xml` 로 실려 런타임 색인이 도메인 색인 뒤 층으로 합친다(`MaterialTagIndex::loadMounted`). 줄은 쿠커와 같은 `MaterialTagIndex::makeEntry` 다.
         * @return 머티리얼을 읽지 못하면 이유를 오류로 남기고 false 입니다(색인에서 빼고 넘어가지 않는다).
         */
        [[nodiscard]] static bool addMaterialTags( const string& relativePath, const vector<uint8>& bytes, const AbsolutePath& sourcePath, MaterialTagIndex& inoutIndex );
    };
} // namespace sw
