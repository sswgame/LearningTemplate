/**
 * @file EditorSelfTestCase.h
 * @brief 에디터 자체 테스트 케이스의 태그 · 거르개와 등록 매크로입니다. 실행기(`Editor/Automation/EditorSelfTestRunner.h`)는 위 층에 있고, 케이스는 자기가 다루는 층을 비춘 `Test/Unit/Editor/<층>/` 에 둡니다.
 * @details 언리얼 `IMPLEMENT_SIMPLE_AUTOMATION_TEST` 가 Core 에 있고 실행기(Automation Controller)가 위 모듈에 있는 꼴이다. Core 실행기만 include 하므로 어느 에디터 층에서나 쓴다.
 *          케이스가 여러 프레임에 걸쳐 들고 가는 값은 `test::TestStepContext::getTestState<T>()` 의 프로브 구조체에 둔다. 함수 포인터라 상태를 받지 못하는 콜백은
 *          `test::TestStepContext::findRunningStepContext()->findTestState<T>()` 로 찾는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestStepContext.h"

namespace sw::editor
{
    /** @brief 에디터 자체 테스트 케이스를 고르는 값입니다. 등록 매크로 · 실행기 · Test Runner 창이 같은 값을 씁니다. */
    struct EditorSelfTestCase
    {
        /** @brief 에디터 프레임이 있어야 하는 케이스가 모두 다는 태그입니다(`SW_EDITOR_SELF_TEST` 가 붙인다). */
        static constexpr const utf8* kTag = "editorApp";
        /**
         * @brief 판정이 백엔드에 달린 케이스의 태그입니다(GPU 수명 결함이 검증 레이어 로그로만 드러난다 · GPU 값을 본다). `SW_TEST_CASE_STEPPED( …, ._pTags = EditorSelfTestCase::kEveryBackendTags )` 로 적습니다.
         * @details 시나리오 `self_tests_gpu` 가 `[everyBackend]` 를 모든 백엔드에서, `self_tests` 가 나머지를 백엔드 하나에서 돌린다.
         */
        static constexpr const utf8* kEveryBackendTags = "editorApp everyBackend";
        /** @brief 에디터 자체 테스트를 고르는 기본 거르개입니다. */
        static constexpr const utf8* kDefaultFilter = "[editorApp]";
        /** @brief 실행이 고르는 소스 폴더입니다. 에디터 모듈 · 편집기 플러그인 · 키트의 에디터 확장이 모두 `Editor/` 폴더다. */
        static constexpr const utf8* kSourceFolder = "/Editor/";
    };
} // namespace sw::editor

/**
 * @brief 에디터 자체 테스트 하나를 등록합니다 — `SW_EDITOR_SELF_TEST( hierarchy, tagFilter, &Internal::runHierarchyTagFilter )`. 이름은 `<영역>.<무엇>` 입니다.
 * @details 단계형 케이스(`SW_TEST_CASE_STEPPED`)에 `EditorSelfTestCase::kTag` 를 붙여 등록한다. 창 · GPU 없는 `App --test-editor` 는 이 태그를 빼므로 프레임 없는 실행에서 돌지 않는다.
 * @param func `test::TestStep ( test::TestStepContext& )` 함수입니다.
 */
#define SW_EDITOR_SELF_TEST( area, what, func )                                          \
    SW_TEST_CASE_STEPPED( area, what, ._pTags = ::sw::editor::EditorSelfTestCase::kTag ) \
    {                                                                                    \
        return (func)( context );                                                        \
    }
