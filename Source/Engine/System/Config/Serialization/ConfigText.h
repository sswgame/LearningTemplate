/**
 * @file ConfigText.h
 * @brief 설정 JSON 글을 글로 다루는 함수 묶음입니다(섹션 떼어 내기 · 두 글의 같은 칸 찾기). 값은 `ConfigSubsystem` 이 형식으로 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    /**
     * @struct ConfigText
     * @brief 설정 JSON 글의 가공 함수입니다(전부 static).
     */
    struct SW_API ConfigText
    {
        /**
         * @brief 설정 글 @p jsonText 의 맨 위 키 @p pSection 값만 JSON 글로 돌려줍니다. 형식 하나가 큰 파일의 섹션 하나만 갖는 읽기(`ConfigSubsystem::parseConfig`)의 앞 단계다.
         * @return 섹션이 없으면 `NotFound`, 글이 JSON 객체가 아니거나 섹션이 객체가 아니면 `InvalidArgument` 입니다. 오류 대상은 `경로:섹션` 이다.
         */
        [[nodiscard]] static expected<string> extractSection( string_view jsonText, const utf8* pPathLabel, const utf8* pSection );
        /**
         * @brief 설정 글 @p jsonText 에서 점으로 이은 경로 @p pDottedPath(`_mapKit.account._listSeedTestAccount`)의 값만 JSON 글로 돌려줍니다. 값은 객체 · 배열 · 스칼라 무엇이든 된다.
         * @details 큰 설정의 안쪽 몫 하나만 자기 형식으로 읽는 쪽(다른 모듈의 설정 형식을 볼 수 없는 개발 명령)이 `JSONFields` 앞에서 쓴다.
         * @return 경로가 끊기면 `NotFound`, 글이 JSON 이 아니면 `InvalidArgument` 입니다. 오류 대상은 `경로:<점 경로>` 이고 값은 싣지 않는다(비밀번호가 들 수 있다).
         */
        [[nodiscard]] static expected<string> extractValue( string_view jsonText, const utf8* pPathLabel, const utf8* pDottedPath );
        /**
         * @brief @p fileJSON 의 키마다 @p leftJSON 과 @p rightJSON 의 값이 같은 JSON 이면 그 경로(`_window._width`)를 모읍니다. 구조체 칸은 안으로 들어간다.
         * @return 셋 가운데 하나라도 JSON 이 아니면 없음입니다.
         */
        [[nodiscard]] static optional<vector<string>> findEqualKeys( string_view fileJSON, string_view leftJSON, string_view rightJSON );
    };
} // namespace sw
