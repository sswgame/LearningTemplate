/**
 * @file EditorSelfTestCase.h
 * @brief 에디터 자체 테스트 케이스의 등록 줄(`SW_EDITOR_SELF_TEST`)과 태그입니다. 실행기(`EditorSelfTestRunner`)는 개발 모듈 EditorDev 에 있다.
 * @details 등록 줄은 아래 모듈에, 실행기는 개발 모듈에 둔다(언리얼 `IMPLEMENT_SIMPLE_AUTOMATION_TEST` 가 Core, AutomationController 가 Developer 인 자리).
 *          확장 모듈의 자체 테스트는 자기 이미지 안의 결속기 · 모델을 확인해야 해서 확장 DLL 에 남고, 이 헤더만 본다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/TestFramework/TestCaseRegistration.h"
#include "Core/TestFramework/TestStepContext.h"

namespace sw::editor
{
    /** @struct EditorSelfTestCase @brief 에디터 자체 테스트 케이스의 약속입니다. */
    struct EditorSelfTestCase
    {
        /** @brief 에디터 프레임이 있어야 하는 케이스의 태그입니다. 창 · GPU 없는 `App --test-editor` 는 이 태그를 빼므로 프레임 없는 실행에서 돌지 않는다. */
        static constexpr const utf8* kTag = "editorApp";
    };
} // namespace sw::editor

/**
 * @brief 에디터 자체 테스트 하나를 등록합니다 — `SW_EDITOR_SELF_TEST( hierarchy, tagFilter, &Internal::runHierarchyTagFilter )`. 이름은 `<영역>.<무엇>` 입니다.
 * @details 단계형 케이스(`SW_TEST_CASE_STEPPED`)에 태그 `EditorSelfTestCase::kTag` 를 붙여 등록한다.
 * @param func `test::TestStep ( test::TestStepContext& )` 함수입니다.
 */
#define SW_EDITOR_SELF_TEST( area, what, func )                                         \
    SW_TEST_CASE_STEPPED( area, what, ._tags = ::sw::editor::EditorSelfTestCase::kTag ) \
    {                                                                                   \
        return (func)( context );                                                       \
    }
