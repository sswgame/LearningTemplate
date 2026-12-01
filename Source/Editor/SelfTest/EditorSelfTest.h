/**
 * @file EditorSelfTest.h
 * @brief 에디터 안에서 프레임을 돌며 도는 테스트(에디터 자체 테스트)를 Core 실행기(`test::TestRunner`)로 돌립니다. 언리얼 Automation(latent command), 유니티 PlayMode 테스트 자리입니다.
 *
 * @details 패널, 위젯, 도킹처럼 에디터 범위와 ImGui 프레임이 모두 있어야 재현되는 동작을 테스트한다. 케이스는 자기 .cpp 에서 `SW_EDITOR_SELF_TEST` 한 줄로
 *          단계형 케이스(`SW_TEST_CASE_STEPPED`, 태그 `editorApp`)를 등록한다. 에디터 화면이 필요한 보통 케이스(`SW_TEST_CASE( …, ._tags = "editorApp" )`)도 같은 실행에서 돈다.
 *          실행은 시나리오 단계 `<EditorSelfTest filter>` 와 Test Runner 창이 건다. 실행기는 제 스레드에서 돌고(`test::HostFrameTestRun`), 케이스 본문은
 *          `ImGuiEditor::updateUI` 가 패널을 그린 뒤 프레임마다 부르는 `runFrame` 안에서 한 단계씩 돈다.
 *          결과는 실행기의 케이스 줄 꼴(`[       OK ] <이름>`, `[  FAILED  ] <이름> - <이유>`)로 로그에 남기고, 끝에 끝 줄 `EDITOR_TEST_RESULT=<결과> run=… failed=… skipped=…`(`test::TestResultLine`)을 남긴다.
 *          케이스가 여러 프레임에 걸쳐 들고 가는 값은 `test::TestStepContext::getTestState<T>()` 의 프로브 구조체에 둔다. 함수 포인터라 상태를 받지 못하는 콜백은
 *          `test::findRunningStepContext()->findTestState<T>()` 로 찾는다.
 */
#pragma once
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/TestFramework/TestCaseRegistration.h"
#include "Core/TestFramework/TestStepContext.h"

#include "Editor/Common/EditorExports.h"

namespace sw::editor
{
    /** @brief 에디터 자체 테스트 하나의 결과입니다. Test Runner 창과 감시 값이 읽습니다. */
    struct EditorSelfTestResult
    {
        string _id;
        string _reason;          ///< 첫 실패 줄. 통과했으면 빈 문자열이다
        uint32 _frameCount{ 0 }; ///< 쓴 단계(에디터 프레임) 수. 보통 케이스는 0 이다
        bool   _bPassed{ false };
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct EditorSelfTestRunner
     * @brief 에디터 자체 테스트 실행의 진입점입니다(전부 static). 상태는 에디터 서브시스템이 소유해 에디터 범위와 함께 생기고 사라진다.
     * @details 한 번에 한 실행만 돈다. 실행하는 동안 위젯 레이블 기록을 켜고, 끝나면 시작 전 상태로 되돌린다(시나리오가 켜 둔 기록을 끄지 않는다).
     */
    struct SW_EDITOR_API EditorSelfTestRunner
    {
        /** @brief 에디터 자체 테스트를 고르는 기본 거르개입니다. 에디터 프레임이 있어야 하는 케이스는 모두 이 태그를 단다(`SW_EDITOR_SELF_TEST` 가 붙인다). */
        static constexpr const utf8* kDefaultFilter = "[editorApp]";
        /** @brief 실행이 고르는 소스 폴더입니다. 에디터 모듈 · 편집기 플러그인 · 키트의 에디터 확장이 모두 `Editor/` 폴더다. */
        static constexpr const utf8* kSourceFolder = "/Editor/";

        /** @brief 실행이 있으면 실행기가 맡긴 케이스 본문을 이번 프레임에 부릅니다. 끝났으면 결과를 남깁니다. ImGui 프레임 안에서 호출합니다. */
        static void runFrame();
        /** @brief 거르개 @p filter(`TestRunner` 거르개 문법)에 맞는 케이스를 다음 프레임부터 돌립니다. 이미 도는 실행이 있거나 에디터 범위가 없으면 false 입니다. */
        [[nodiscard]] static bool requestRun( string_view filter );
        /** @brief 실행이 진행 중이면 true 입니다. */
        static bool isRunning();
        /** @brief 지금 도는 케이스 · 단계와 정지 대기 중이면 그 까닭을 한 줄로 돌려줍니다(바깥 그물인 시나리오 벽시계 상한에 걸릴 때 붙인다). 실행이 없으면 "not running" 입니다. */
        static string describeProgress();
        /** @brief 마지막(또는 현재) 실행의 결과입니다. 끝난 케이스만 담깁니다. 에디터 범위가 없거나 실행한 적이 없으면 비어 있습니다. */
        static vector_reference<const EditorSelfTestResult> getResults();
    };
} // namespace sw::editor

/**
 * @brief 에디터 자체 테스트 하나를 등록합니다 — `SW_EDITOR_SELF_TEST( hierarchy, tagFilter, &Internal::runHierarchyTagFilter )`. 이름은 `<영역>.<무엇>` 입니다.
 * @details 단계형 케이스(`SW_TEST_CASE_STEPPED`)에 태그 `editorApp` 을 붙여 등록한다. 창 · GPU 없는 `App --test-editor` 는 이 태그를 빼므로 프레임 없는 실행에서 돌지 않는다.
 * @param func `test::TestStep ( test::TestStepContext& )` 함수입니다.
 */
#define SW_EDITOR_SELF_TEST( area, what, func )              \
    SW_TEST_CASE_STEPPED( area, what, ._tags = "editorApp" ) \
    {                                                        \
        return (func)( context );                            \
    }
