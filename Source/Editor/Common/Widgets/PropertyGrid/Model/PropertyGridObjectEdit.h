/**
 * @file PropertyGridObjectEdit.h
 * @brief 오브젝트 하나를 바꾸는 인스펙터 편집의 공용 진입점입니다. 인스펙터 패널과 프로퍼티 그리드가 같은 규칙을 쓰도록 한 곳에 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/string.h"

#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/EditorExports.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

namespace sw::editor
{
    /**
     * @struct PropertyGridObjectEdit
     * @brief 인스펙터에서 오브젝트 하나를 바꾸는 편집을 되돌리기 규칙에 맞춰 적용하는 도우미입니다.
     */
    struct SW_EDITOR_API PropertyGridObjectEdit
    {
        /**
         * @brief 오브젝트 하나를 바꾸는 인스펙터 편집입니다. 길은 `EditorPlaySessionSubsystem::routeSceneEdit` 하나가 정한다.
         * @details 이름, 활성, 부모 해제, 컴포넌트 활성, 컴포넌트 제거가 이 함수를 지난다. 정지면 되돌리기 기록과 씬 dirty 를 남기고(기록 없이 바꾸면
         *          씬을 닫을 때 묻지도 않고 사라진다), 플레이 중이면 사본을 바로 바꾸고(Stop 이 되돌린다), 정지인데 베이크가 편집을 잠갔으면 바꾸지 않는다.
         *          부른 쪽이 연 거래 구간 @p transaction 안에서만 부른다.
         */
        template <typename EditFunc>
        static void applyObjectEdit( EditorTransaction& transaction, GameObject* pObject, string_view undoLabel, EditFunc&& edit )
        {
            if ( pObject == nullptr )
                return;
            const string action( undoLabel );
            switch ( EditorPlaySessionSubsystem::routeSceneEdit( action.c_str() ) )
            {
                case EditorSceneEditRoute::Refused:
                {
                    return;
                }
                case EditorSceneEditRoute::PlayCopy:
                {
                    edit();
                    return;
                }
                case EditorSceneEditRoute::Record:
                {
                    const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pObject );
                    edit();
                    EditorSceneCommands::commitModify( transaction, pObject, beforeSnapshot, undoLabel );
                    return;
                }
            }
        }
    };
} // namespace sw::editor
