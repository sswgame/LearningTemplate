/**
 * @file WaterRippleRenderer.h
 * @brief 물 잔물결 층 — 항적 원천(`WaterWakeComponent`)이 누른 물이 퍼지고 거품이 남는 것을 컴퓨트로 시뮬레이션합니다(언리얼 Water 의 Fluid Simulation, 유니티 HDRP 의 Deformer · Foam Generator 자리). 렌더 스레드가 씁니다.
 * @details 시점을 따라가는 월드 창(한 변 `kWindowExtent`, 격자 `SW_WATER_RIPPLE_SIZE` 의 제곱)의 높이 · 거품을 구조 버퍼 둘에 번갈아 풀고(water/water_ripple_simulate.hlsl),
 *          같은 값을 RGBA16F 텍스처에도 쓴다. 물 셰이더(water/water_ripple.hlsli)가 노멀 기울임과 거품으로 읽는다. 창과 텍셀 크기는 엔진 상수
 *          `g_WaterRippleParams` · `g_WaterRippleControl` 로, 텍스처(`findLayerTexture`)는 엔진 텍스처 칸 `EngineTextureRole::WaterRipple` 로 간다.
 *          그림 전용이다. 부력 · 수면 질의(게임 판정)는 CPU 의 거스트너 식 그대로다. 원천이 `kIdleLimit` 동안 없으면 가라앉은 것으로 보고 쉰다.
 *          발 · 탄 · 강체가 한 번 누른 고리는 이 층이 아니라 표면 변형 층의 물결 채널(`SurfaceDeformSubsystem::applyRipple`)이다. 고리(반지름 0.25 m 안팎)는 이 층의 텍셀(0.25 m)로 풀 수 없고,
 *          그 채널의 칸으로 이 창(64 m)을 CPU 에서 풀면 칸이 너무 많아 나눴다. 물 셰이더는 두 기울기를 차례로 더한다.
 *          상태는 씬의 것이다 — 씬이 바뀌거나 비워지면(`RenderFramePacket::_environmentIdentity`) 빈 물에서 다시 시작한다.
 *          프레임 차례: `beginFrame`(걸음 · 창 정하기 — 엔진 상수 시드 앞) → `prepareFrame`(버퍼 · 원천 올리기 — 기록 전) → `simulate`(디스패치 — 프레임 시작).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/World/Environment/Water/WaterWakeComponent.h"

#include "shared/common/root_constant_blocks.hlsli"
#include "shared/water/water_ripple_math.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;
    class RHIUploadPhase;
    struct ComputePipeline;

    /**
     * @class WaterRippleRenderer
     * @brief 물 잔물결 층의 GPU 상태 · 시뮬레이션입니다(파일 머리말 참고).
     */
    REFLECT( DevReflect )
    class SW_API WaterRippleRenderer
    {
    public:
        REFLECT_BODY( DevReflect );
        /// @brief 창 한 변(m)입니다. 텍셀 하나는 이것 / `SW_WATER_RIPPLE_SIZE`(0.25 m)다.
        static constexpr float32 kWindowExtent = 64.0f;
        static constexpr float32 kTexelSize    = kWindowExtent / static_cast<float32>( SW_WATER_RIPPLE_SIZE );
        /// @brief 잔물결이 퍼지는 속력(m/s)입니다.
        static constexpr float32 kWaveSpeed = 4.0f;
        /// @brief 높이가 줄어드는 비율(1/s)과 거품이 사라지는 비율(1/s)입니다.
        static constexpr float32 kHeightDamping = 0.6f;
        static constexpr float32 kFoamDecay     = 0.35f;
        /// @brief 한 걸음의 상한(초)입니다. 긴 멈춤 뒤 첫 걸음이 격자를 터뜨리지 않게 한다.
        static constexpr float32 kMaxStepSeconds = 1.0f / 30.0f;
        /// @brief 한 걸음에 반지름의 이 배수보다 멀리 옮긴 원천은 순간이동으로 보고 누르지 않습니다.
        static constexpr float32 kTeleportRadiusScale = 4.0f;
        /// @brief 원천 없이 이만큼 걸으면 가라앉은 것으로 보고 쉽니다. 거품은 `kFoamDecay` 로 이때 3% 만 남아 층을 꺼도 튀지 않는다.
        static constexpr Duration kIdleLimit = Duration::fromSeconds( 10 );

        WaterRippleRenderer();
        ~WaterRippleRenderer();

        WaterRippleRenderer( const WaterRippleRenderer& )            = delete;
        WaterRippleRenderer& operator=( const WaterRippleRenderer& ) = delete;

        /**
         * @brief 이번 프레임의 걸음(창 · 원천 · 계수)을 정합니다. 장치를 건드리지 않는다 — 엔진 상수 시드보다 먼저 부릅니다.
         * @param listSource    패킷이 실은 항적 원천
         * @param sceneIdentity 원천이 든 씬의 정체성(`SceneEnvironmentSubsystem::getIdentity`). 지난번과 다르면 지난 씬의 물결 · 거품을 잇지 않는다
         * @param viewPosition  창이 따라갈 시점 자리(월드)
         * @param time          환경 시간(초). 지난번과의 차가 이번 걸음 길이다(멈춘 프레임은 걷지 않는다)
         * @param bSupported    설정이 켜져 있고 장치가 컴퓨트를 갖췄다
         */
        void beginFrame( const vector<WaterWakeDrawData>& listSource, const IdentityToken& sceneIdentity, const float3& viewPosition, float32 time, bool bSupported );
        /** @brief 정한 걸음이 있으면 버퍼 · 텍스처를 갖추고 원천을 올립니다. 못 갖추면 걸음을 버리고 층을 끕니다. 기록 시작 전에 부릅니다. */
        void prepareFrame( const RHIUploadPhase& phase );
        /** @brief 정한 걸음을 디스패치합니다(프레임 시작, 렌더 패스 밖). 디스패치하지 못한 걸음은 남아 다음 `beginFrame` 이 빈 물에서 다시 시작합니다. */
        void simulate( IRHICommandList& cmd, const ComputePipeline& pipeline );
        void release( IRHIDevice* pDevice );

        /** @brief 엔진 상수 `g_WaterRippleParams` — (창 최소 x, 창 최소 z, 1 / 창 너비, 켬 1). 텍스처에 값이 없으면 0 이다. */
        float4 makeShaderParams() const;
        /** @brief 엔진 상수 `g_WaterRippleControl` — (텍셀 크기 m, 0, 0, 0). */
        float4 makeShaderControl() const;
        /** @brief 물 셰이더가 읽을 상태 텍스처입니다(`simulate` 뒤에 부릅니다). 층이 없으면 nullptr 입니다. */
        const RHITextureSlot* findLayerTexture() const { return _bHasState != SW_FALSE ? &_output : nullptr; }
        /** @brief 이번 프레임의 걸음이 받은 원천 수입니다(감시 값 `Render.WaterRippleSources`). */
        uint32 getSourceCount() const { return _sourceCount; }
        /** @brief 이번 게임 인스턴스에서 디스패치한 걸음 수입니다(감시 값 `Render.WaterRippleSteps`). 어느 스레드에서 읽어도 됩니다. */
        const DevCounter& getStepCount() const { return _stepCount; }
        /** @brief 걸음 수를 0 으로 돌립니다(게임 인스턴스 경계 — `FrameRenderer::resetGameInstanceCounters`). */
        void resetCounters() { _stepCount.reset(); }

    private:
        /** @brief 원천 하나의 지난 자리입니다. */
        struct TrackedSource
        {
            uint64 _key{ 0 };
            float3 _position{};
            bool   _bSeen{ false };
        };

        /** @brief 원천마다 속력을 재어 이번 걸음의 원천 원소를 채우고 그 수를 돌려줍니다. 목록에 없는 원천의 지난 자리는 잊는다. */
        uint32             writeSources( const vector<WaterWakeDrawData>& listSource, float32 deltaTime );
        [[nodiscard]] bool ensureResources( IRHIDevice& device );
        /** @brief 지난 상태 · 원천 자리를 잇지 않게 합니다. 다음 걸음은 빈 물에서 시작한다. */
        void discardState();
        /** @brief 시점 좌표 @p viewCoordinate 가 창 가운데에 오는 창의 첫 텍셀 번호(월드 격자)입니다. 텍셀 단위로만 옮겨 잔물결이 물 위에서 미끄러지지 않는다. */
        FUNCTION( TestCallable )
        static int32 computeOriginCell( float32 viewCoordinate );
        /**
         * @brief 원천 @p draw 가 @p lastPosition 에서 @p deltaTime 초 동안 움직인 속력의 세기(0..1)입니다. `_fullSpeed` 이상이면 1 이다.
         * @details 멈춘 프레임(@p deltaTime 0)과 순간이동(`kTeleportRadiusScale`)은 0 이다.
         */
        FUNCTION( TestCallable )
        static float32 computeSourceStrength( const WaterWakeDrawData& draw, const float3& lastPosition, float32 deltaTime );

    private:
        RHIStructuredBuffer                  _arrState[2];       ///< 상태(텍셀마다 float4) 둘 — 걸음마다 읽는 쪽과 쓰는 쪽을 바꾼다
        RHIStructuredBuffer                  _sources;           ///< 원천 원소(원천마다 둘, 상한 `SW_WATER_RIPPLE_SOURCE_CAPACITY`)
        RHITextureSlot                       _output;            ///< 물 셰이더가 샘플하는 상태 텍스처(RGBA16F)
        vector<TrackedSource>                _listTracked;       ///< 지난 프레임의 원천 자리
        vector<float4>                       _listSourceElement; ///< 이번 걸음의 원천 원소(다시 쓰는 버퍼)
        shadermath::WaterRippleRootConstants _constants;         ///< 이번 걸음의 루트 상수(출력 번호는 디스패치가 채운다)
        IdentityToken                        _sceneIdentity;     ///< 상태가 든 씬(토큰을 쥐어 주소가 다시 쓰이지 않는다)
        int32                                _originCellX;       ///< 텍스처가 담은 창의 첫 텍셀(월드 격자)
        int32                                _originCellZ;
        float32                              _previousTime;
        uint32                               _readIndex;        ///< 가장 새 상태가 든 버퍼(다음 걸음의 지난 상태)
        DevCounter                           _stepCount;        ///< 디스패치한 걸음 수(누적)
        Duration                             _idleTime;         ///< 원천 없이 걸은 시간
        uint32                               _sourceCount;      ///< 이번 걸음의 원천 수
        uint8                                _bStepPending : 1; ///< 정했으나 아직 디스패치하지 않은 걸음이 있다
        uint8                                _bHasState    : 1; ///< 상태 · 텍스처에 이 창의 값이 있다(한 번이라도 걸었고 쉬지 않았다)
    };
} // namespace sw
