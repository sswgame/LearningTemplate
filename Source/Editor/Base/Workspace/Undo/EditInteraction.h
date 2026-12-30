/**
 * @file EditInteraction.h
 * @brief 편집 알림이 위젯 상호작용(끌기 · 글 입력) 도중인지 끝인지를 나타냅니다. 되돌리기가 이 값으로 단계를 묶습니다.
 * @details 언리얼 `EPropertyChangeType::Interactive` / `ValueSet`, Godot `UndoRedo::MergeMode` 와 같은 자리입니다. bool 인자는 호출부가 리터럴을 넘겨 뜻이 보이지 않았습니다.
 *          ImGui 위젯 상태에서 이 값을 만드는 곳은 `EditorWidgets::getEditInteraction` 하나입니다.
 *          되돌리기 스택과 기록기가 함께 쓰는 저장 지점(`EditSavePoint`)도 여기 둡니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /** @brief 편집 하나의 상호작용 단계입니다. */
    ENUM()
    enum class EditInteraction : uint8
    {
        Commit,     ///< 끝난 편집(단발 편집이거나 위젯을 놓았다) — 바로 한 단계로 기록한다
        Continuous, ///< 위젯이 아직 활성이다 — 이어지는 편집을 쥐었다가 놓을 때 한 단계로 묶는다
    };

    /**
     * @struct EditSavePoint
     * @brief 저장한 상태의 판 번호입니다. 미저장인지 가르는 번호 비교는 `isAt` 하나입니다.
     * @details 스택의 판 번호(`CommandStack::getVersion`)와 기록기의 편집 단계 번호(`UndoRecorder::getEditStep`)가 함께 쓴다. 스택 하나를 파일 여럿이 나눠 쓰면 파일마다 기록기의 것을 본다.
     */
    struct EditSavePoint
    {
        uint64 _version{ 0 };

        [[nodiscard]] bool isAt( uint64 version ) const { return version == _version; }
    };
} // namespace sw::editor
