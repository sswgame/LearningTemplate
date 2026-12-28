/**
 * @file SceneEnvironmentSubsystem.h
 * @brief 씬에 하나뿐인 환경 상태(하늘 · 안개 · 표면 변형 · 전역 머티리얼 값)의 칸입니다(씬 서브시스템) — 렌더러는 이 칸만 읽고 컴포넌트 · 기능 서비스를 모릅니다.
 * @details 씬에 하나뿐인 것은 칸 하나에 둔다(언리얼 `FScene::AddExponentialHeightFog` · Godot `Environment` 자리). 서비스마다 가상 기여 함수를 두면
 *          둘이 맡을 때 등록 순서가 조용히 이기고, 코어가 기능 층 형식을 알아야 한다.
 *          - 표면 변형: 값 칸. 바뀌는 곳이 그 서비스의 `update` 하나라(`SurfaceDeformSubsystem`) 그 끝에 값을 쓴다.
 *          - 하늘 · 안개: 물을 때 컴포넌트를 찾는다(`SkyComponent::tryGetSky` · `FogComponent::tryGetFog`). 안개는 보는 위치(물속)에 따라 값이 달라 값으로 둘 수 없다.
 *            하늘은 방향광 · 편집한 값에 기대고 에디터가 멈춘 동안 씬 서브시스템이 돌지 않아(`SceneTick::Pause`) 값 칸이면 멈춘 하늘이 남는다 — 그래서 안개처럼 물을 때 찾는다.
 *          - 전역 머티리얼 값(`MaterialGlobals`): 환경 시간 · 기준 시점은 `update` 가 쓰고(에디터 편집 중에는 돌지 않아 0 이다 — 멈춘 바람), 날씨는 물을 때 묶음에서 읽는다.
 *            묶음은 씬이 사는 동안 쥔다 — 씬이 비워지면 놓아 다음 씬이 파일 값에서 시작한다.
 *          하늘 · 안개를 맡는 쪽은 컴포넌트 하나뿐이라 갈아 끼우는 칸(델리게이트 · 묶기)을 두지 않는다 — 다른 원천이 생기면 그때 이 찾기를 고친다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Environment/Surface/SurfaceDeformBinding.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"

namespace sw
{
    struct FogSettings;
    class GameObjectManager;
    struct MaterialGlobals;
    class MaterialParameterCollection;
    struct RainOcclusionSettings;
    struct SkyGradient;

    /** @class SceneEnvironmentSubsystem @brief 씬의 하늘 · 안개 · 표면 변형 · 전역 머티리얼 값 칸입니다(파일 머리말 참고). 게임 스레드에서만 씁니다. */
    class SW_API SceneEnvironmentSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 하늘 · 안개 · 표면 변형 그리기 상태다.
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "SceneEnvironmentSubsystem", MemoryTag::Scene );

        explicit SceneEnvironmentSubsystem( GameObjectManager& manager );

        /**
         * @brief 결정적 실행이 바람 · 파도 시간을 0 에 멈췄으면 true 입니다(`DeterministicRunPolicy::setFreezeEnvironmentTime`). 엔진 서비스가 묶이지 않았으면 false 입니다.
         * @details 환경 시간을 따로 흘리는 곳(이 서브시스템의 바람 시간, `WaterBodyComponent` 의 파도 시간)이 모두 이 함수로 묻는다.
         */
        [[nodiscard]] static bool isEnvironmentTimeFrozen();
        /** @brief 환경 시간과 기준 시점(게임 카메라)을 이번 프레임의 값으로 씁니다. 결정적 실행(`isEnvironmentTimeFrozen`)이면 시간은 멈춘다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 표면 변형 값과 전역 머티리얼 값을 비우고 새 정체성을 받습니다. */
        void onSceneCleared() override;

        /**
         * @brief 지금 담긴 씬 내용의 정체성입니다. 씬을 비울 때마다 바뀐다.
         * @details 프레임을 넘어 쌓이는 월드 공간 렌더 상태(`WaterRippleRenderer`)가 이것으로 지난 씬의 것을 버린다. 환경 시간은 비울 때 0 으로 돌아가도 새 씬이 앞 시간을 금방 넘어 구별하지 못한다.
         */
        const IdentityToken& getIdentity() const { return _identity; }

        /** @brief 표면 변형 값을 씁니다(텍스처가 선 뒤 — `SurfaceDeformSubsystem::update`). */
        void setSurfaceDeform( const SurfaceDeformBinding& binding );
        /** @brief 표면 변형 값을 비웁니다(층 없음 — 셰이더가 정점을 옮기지 않는다). */
        void clearSurfaceDeform();

        /** @brief 이 씬의 하늘입니다 — 씬에 하나뿐인 활성 하늘 컴포넌트(`SkyComponent::tryGetSky`). 없거나 둘 이상이면 false 입니다. */
        [[nodiscard]] bool tryGetSky( SkyGradient& outGradient ) const;
        /** @brief @p viewPosition 에서 보는 안개입니다 — 물속이면 물의 안개가 컴포넌트의 값을 덮는다(`FogComponent::tryGetFog`). 안개가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetFog( const float3& viewPosition, FogSettings& outSettings ) const;
        /** @brief 이 씬의 비 가림 맵 값입니다(`RainOcclusionComponent::tryGetRainOcclusion`). 없으면 false 입니다. */
        [[nodiscard]] bool tryGetRainOcclusion( RainOcclusionSettings& outSettings ) const;
        /** @brief 표면 변형 층입니다. 값이 없으면 빈 값(핸들 없음)을 쓰고 false 입니다. */
        [[nodiscard]] bool tryGetSurfaceDeform( SurfaceDeformBinding& outBinding ) const;
        /**
         * @brief 이번 프레임의 전역 머티리얼 값입니다(렌더 패킷이 싣는다). 처음 부를 때 날씨 묶음(`EngineDefaultAssets::_materialGlobals`)을 받아 쥡니다.
         * @details 묶음을 읽지 못하거나 전역 칸이 빠지면 오류를 한 번 남기고 그 칸은 0(맑음)이다 — 프레임마다 다시 읽지 않는다.
         */
        [[nodiscard]] MaterialGlobals collectMaterialGlobals();

    private:
        const GameObjectManager&                _manager;
        IdentityToken                           _identity; ///< `getIdentity`
        SurfaceDeformBinding                    _surfaceDeform;
        float4                                  _environment;      ///< `MaterialGlobal::Environment` 의 값
        shared_ptr<MaterialParameterCollection> _globalParameters; ///< 전역 값을 먹이는 묶음(쥔 동안 런타임 값이 산다)
        uint8                                   _bHasSurfaceDeform          : 1;
        uint8                                   _bGlobalParametersRequested : 1; ///< 묶음을 청했다(실패해도 다시 청하지 않는다)
    };
} // namespace sw
