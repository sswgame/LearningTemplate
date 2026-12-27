/**
 * @file SceneViewSubsystem.h
 * @brief 씬 뷰 창 밖(개발 명령 · 다른 패널 · 시각화 등록 줄 · 감시 값)에서 닿는 씬 뷰 상태의 주인입니다 — 창에 넣은 요청과 모양 손잡이 도구 한 벌. ImGui 를 모릅니다.
 * @details Model 은 창 헤더를 보지 않아 창 멤버로 둘 수 없다. 언리얼이 뷰포트 도구 상태를 `UEditorSubsystem` · 에디터 모드에 두는 것과 같은 자리다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Panels/Level/Scene/Model/SceneViewModel.h"

namespace sw::editor
{
    struct PropertyShapeHandleSession;

    /**
     * @class SceneViewSubsystem
     * @brief 에디터 범위 서브시스템입니다. UI 스레드에서만 쓴다.
     */
    class SceneViewSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "SceneViewSubsystem", MemoryTag::Editor );

        SceneViewSubsystem();
        ~SceneViewSubsystem() override;
        SceneViewSubsystem( const SceneViewSubsystem& )            = delete;
        SceneViewSubsystem& operator=( const SceneViewSubsystem& ) = delete;

        void resetToFreshEditor() override;

        /** @brief 창이 다음에 그릴 때 꺼낼 요청을 쌓습니다. */
        void pushRequest( SceneViewRequest request ) { _listRequest.push_back( std::move( request ) ); }
        /** @brief 쌓인 요청 하나를 앞에서 꺼냅니다. 없으면 false 입니다. */
        [[nodiscard]] bool popRequest( SceneViewRequest& outRequest );
        /** @brief 선언형 모양 손잡이 도구 한 벌입니다. */
        PropertyShapeHandleSession& getPropertyShapeSession() { return *_pPropertyShapeSession; }

    private:
        vector<SceneViewRequest>               _listRequest;
        unique_ptr<PropertyShapeHandleSession> _pPropertyShapeSession; ///< 널이 되지 않는다 — 스냅샷을 들어 대입할 수 없어 되돌릴 때 새로 만든다
    };
} // namespace sw::editor
