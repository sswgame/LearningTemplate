/**
 * @file ISceneRenderBinding.h
 * @brief 씬 매니저가 렌더 쪽에 맡기는 일입니다 — 월드 코어(층 5)는 GPU 디바이스와 메시 컴포넌트를 모릅니다. 구현은 렌더러의 `SceneRHISubsystem` 이고, 걸려 있지 않으면(전용 서버 · 테스트) 그리는 준비를 건너뜁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/ComponentHandle.h"

namespace sw
{
    class FrameTimeBudget;
    class Scene;

    /** @brief 씬 하나에 렌더 기본값을 나눠 거는 일의 진행입니다(`ISceneRenderBinding::applySceneDefaults`). 부르는 쪽은 씬마다 새로 만들어 끝날 때까지 들고만 있습니다. */
    struct SceneDefaultsProgress
    {
        vector<ComponentHandle> _listMesh{};          ///< 기본값을 걸 메시 — 프레임 사이에 파괴될 수 있어 핸들이다
        size_t                  _meshCursor{ 0 };     ///< `_listMesh` 에서 다음에 걸 자리
        bool                    _bCollected{ false }; ///< `_listMesh` 를 모았다
    };

    /**
     * @class ISceneRenderBinding
     * @brief 받아들이는 씬의 렌더 기본값 걸기와, 내린 씬의 에셋을 거두기 앞의 렌더 스레드 비우기입니다.
     */
    class ISceneRenderBinding
    {
    public:
        virtual ~ISceneRenderBinding() = default;

        /** @brief 렌더 스레드가 받은 일을 끝낼 때까지 기다립니다(GPU 는 기다리지 않는다) — 이미 낸 패킷이 유예 없이 거둘 에셋을 읽고 있을 수 있습니다. */
        virtual void flushRenderThread() = 0;
        /**
         * @brief @p scene 의 메시에 렌더 에셋과 씬 기본 머티리얼을 걸고 잡은 머티리얼을 올리는 일을, 시작한 @p budget 이 닳을 때까지 합니다. 다 했으면 true, 남았으면 false 이고 다음 프레임에 다시 불러 잇습니다.
         * @details 결과는 한 번에 한 것과 같다. 메시 하나마다 예산을 보고, 머티리얼은 줄이 빌 때까지 프레임마다 하나씩 올린다(렌더러도 프레임마다 제 몫을 올린다). 예산이 무제한이면 메시에 모두 건 뒤 돌아오고, 남은 머티리얼은 기다리지 않는다(렌더러가 이어 올린다).
         */
        [[nodiscard]] virtual bool applySceneDefaults( Scene& scene, SceneDefaultsProgress& progress, const FrameTimeBudget& budget ) = 0;
    };
} // namespace sw
