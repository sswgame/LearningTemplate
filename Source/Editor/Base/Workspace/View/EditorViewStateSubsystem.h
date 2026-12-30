/**
 * @file EditorViewStateSubsystem.h
 * @brief 씬 뷰를 다루는 도구의 상태입니다 — 기즈모 조작 · 뷰포트 선택 잠금 · 카메라 북마크. 저장하지 않습니다. 에디터 범위가 소유합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/View/GizmoOperation.h"

namespace sw::editor
{
    /** @brief 에디터 뷰포트 카메라 북마크입니다. 위치, 회전, 궤도 거리를 저장합니다. 궤도 중심은 이 셋에서 구하므로 따로 저장하지 않습니다. */
    struct CameraBookmark
    {
        string  _name;
        float3  _position{ 0.0f, 0.0f, 0.0f };
        float3  _rotation{ 0.0f, 0.0f, 0.0f };
        float32 _orbitDistance{ 5.0f };
        bool    _bValid{ false };
    };

    /**
     * @class EditorViewStateSubsystem
     * @brief 씬 뷰 · 툴바 · 계층 창이 함께 읽는 뷰 상태입니다. 뷰포트 안의 끌기 도구(`EditorViewportToolSubsystem`)는 뷰포트 층의 것이라 여기 두지 않습니다.
     */
    class SW_EDITOR_API EditorViewStateSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorViewStateSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override;

        GizmoOperation getGizmoOperation() const { return _gizmoTool._operation; }
        void           setGizmoOperation( GizmoOperation operation ) { _gizmoTool._operation = operation; }
        bool           isGizmoLocalSpace() const { return _gizmoTool._bLocalSpace; }
        /** @brief 조작 · 로컬 스페이스를 한 값으로 읽고 씁니다(툴바 위젯이 받고 돌려주는 값). */
        const GizmoToolState& getGizmoTool() const { return _gizmoTool; }
        void                  setGizmoTool( const GizmoToolState& tool ) { _gizmoTool = tool; }

        /** @brief 뷰포트에서 선택하지 못하게 잠갔으면 true 입니다. Hierarchy 에서는 선택할 수 있습니다. 유니티의 Pickability, 언리얼의 잠금에 해당합니다. 저장되지 않습니다. */
        bool isObjectLocked( uint64 objectID ) const;
        /** @brief 뷰포트 선택 잠금을 걸거나 풉니다. */
        void setObjectLocked( uint64 objectID, bool bLocked );

        /** @brief 카메라 북마크를 씁니다. 인덱스는 0~8 이고 슬롯은 1~9 다. */
        void setCameraBookmark( uint32 slot, const CameraBookmark& bookmark );
        /** @brief 슬롯 @p slot 의 북마크입니다. 빈 슬롯이면 nullptr 입니다. */
        const CameraBookmark* getCameraBookmark( uint32 slot ) const;

    private:
        GizmoToolState           _gizmoTool{};
        array<CameraBookmark, 9> _arrCameraBookmark{};
        unordered_set<uint64>    _uniqueLockedObjectID; ///< 뷰포트 선택을 잠근 오브젝트 id. 계층 행 · 피킹 후보마다 묻는다 — 목록이면 오브젝트 수 × 잠근 수다
    };
} // namespace sw::editor
