/**
 * @file VolumetricFogViewModel.h
 * @brief 볼륨 안개 창의 ViewModel — 주 화면 볼륨 상태 · 진단 보기 변수 · 씬의 안개 오브젝트를 값으로 모으고(`gather`), 진단 보기 · 단면 조각 · 안개 고르기 명령을 받습니다.
 *        ImGui 를 모릅니다(`docs/agents/EditorUI.md` MVVM 계약).
 * @details 진단 보기는 개발 빌드 변수(`gv_fogDebugView` · `gv_fogDebugSlice`)라 저장 · 되돌리기에 남지 않는다. 저작 값은 씬의 `FogComponent` 가 정본이라
 *          이 창은 사본을 두지 않고 안개 오브젝트를 골라 인스펙터가 고치게 한다(고르기도 문서 데이터가 아니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameFog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 상태 줄의 무게입니다. 색은 상태에만 쓴다(켜짐은 Success, 문제는 Warning, 그 밖은 흐린 글). */
    ENUM()
    enum class VolumetricFogSeverity : uint8
    {
        Neutral ENUMERATOR( Color = "Base.TextMuted" ), ///< 안개가 없거나 설정이 껐다 — 고칠 것이 아니라 고른 것이다
        Active  ENUMERATOR( Color = "Signal.Success" ), ///< 볼륨이 돈다
        Problem ENUMERATOR( Color = "Signal.Warning" ), ///< 켜려 했는데 못 켰다(파이프라인 · 버퍼 · 디바이스)
    };

    /** @brief 볼륨 안개 창의 ViewModel 입니다(상태 없음 — 정본은 전역 변수와 씬이다). */
    class VolumetricFogViewModel
    {
    public:
        /** @brief 볼륨 안개 창이 한 프레임 그릴 값입니다. 포인터 · 참조를 두지 않는다(MVVM 계약). */
        struct State
        {
            FogVolumeState _volumeState{};    ///< 지난 주 화면 볼륨 안개 상태(`FrameFog::getLastMainVolumeState`)
            string         _debugView{};      ///< `gv_fogDebugView` 의 지금 글(열거 이름)
            int32          _slice{ 0 };       ///< `gv_fogDebugSlice` 의 지금 값
            string         _fogObjectName{};  ///< 씬의 첫 안개 오브젝트 이름
            uint64         _fogObjectID{ 0 }; ///< 그 오브젝트 id(없으면 0)
        };

        /** @brief 상태 줄의 무게입니다. */
        static VolumetricFogSeverity getSeverity( FogVolumeState state );
        /** @brief froxel 단면 · 비교 보기를 쓸 수 있으면 true 입니다(볼륨이 도는 프레임만 — 꺼졌으면 안개 패스가 진단 상수를 끈다). */
        static bool canShowVolumeViews( FogVolumeState state ) { return state == FogVolumeState::Active; }
        /** @brief 창이 그릴 값을 @p outState 에 채웁니다. */
        void gather( State& outState ) const;
        /** @brief 진단 보기를 @p view 로 바꿉니다(개발 변수). */
        void setDebugView( FogDebugView view );
        /** @brief 진단 단면의 거리 조각을 @p slice 로 바꿉니다(개발 변수). */
        void setSlice( int32 slice );
        /** @brief 활성 씬의 오브젝트 @p objectID 를 고릅니다(인스펙터가 안개 값을 보인다). 없는 id 면 아무것도 하지 않습니다. */
        void selectFogObject( uint64 objectID );
    };
} // namespace sw::editor
