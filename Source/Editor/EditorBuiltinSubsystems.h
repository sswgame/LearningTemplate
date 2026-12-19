/**
 * @file EditorBuiltinSubsystems.h
 * @brief 에디터 범위에 들어가는 내장 하위 객체를 정하는 조립점입니다(셸 `ImGuiEditor::initializeEditorScope` 가 부른다).
 */
#pragma once

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"

namespace sw
{
    class SubsystemCollection;
} // namespace sw

namespace sw::editor
{

    /**
     * @struct EditorBuiltinSubsystems
     * @brief 에디터의 내장 하위 객체(선택 · 패널 · 팝업 · 인스펙터 매니저 · 플레이 세션 · 테마 등) 목록과 확장 등록 맞추기입니다.
     * @details 셸은 범위와 생명 주기만 들고, 무엇을 넣는지는 여기가 정한다. 모델 층이 GUI 매니저를 include 하지 않는다.
     */
    struct SW_EDITOR_API EditorBuiltinSubsystems
    {
        /** @brief @p scope 에 내장 하위 객체를 모두 넣습니다. 넣는 순서는 뜻이 없고 초기화 순서는 각자 선언한 의존이 정한다. */
        static void install( SubsystemCollection& scope );

        /**
         * @brief 패널, 팝업, 인스펙터 매니저를 등록 목록과 맞춥니다. 에디터 프레임 앞에서 호출합니다.
         * @details 확장 모듈은 에디터가 뜬 뒤에도 로드되고 언로드된다(핫 리로드). 등록 세대가 같으면 비교 한 번으로 끝난다.
         */
        static void syncExtensionRegistrations();
        /**
         * @brief 모듈을 내릴 때 도는 일(`syncExtensionRegistrations` · 기본값 인스턴스 지우기)이 부르는 서브시스템 이름입니다.
         * @details 그 일을 맡은 `EditorModuleUnloadSubsystem` 의 의존 칸이다. 동기화가 부르는 서브시스템을 바꾸면 바로 위 함수와 함께 이 목록을 고친다(같은 파일).
         */
        static span<const utf8* const> getModuleUnloadDependencies();
    };
} // namespace sw::editor
