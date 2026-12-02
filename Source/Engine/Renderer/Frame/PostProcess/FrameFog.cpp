/**
 * @file FrameFog.cpp
 * @brief 안개 상수와 볼륨 안개(froxel)의 상태 · 상수입니다. 안개 패스와 froxel 패스 둘은 렌더러의 패스 실행이 그린다(`FrameRecorder::executeFogPass` · `executeVolumetricFogPass`).
 * @details 안개는 장면 깊이로 시선 위 광학 두께를 구해 이미 칠한 색 위에 블렌드한다(fog.hlsl). 볼륨 안개를 켜면 주 시점의 뷰 그래프에서 그림자 패스 뒤에
 *          froxel 주입(volumetric_fog.hlsl)이 froxel 마다 빛 산란을 구해 지난 기록과 섞고, 누적 패스가 깊이 방향으로 더해 고정 크기 첨부(FogVolume)에 쓴다. 안개 패스가 그것을 읽는다.
 */
#include "pch.h"

#include "Engine/Renderer/Frame/PostProcess/FrameFog.h"

#include "Core/Concurrency/atomic.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Config/EngineConfig.h"
#include "Engine/Environment/Fog/FogSettings.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Debug/RenderDiagnostics.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    namespace
    {
        struct FrameFogInternal
        {
            /// 비교 보기의 경계(화면 uv.x)입니다 — 화면 반이다(언리얼 분할 비교와 같이 가운데).
            static constexpr float32 kCompareSplit = 0.5f;
            /// 주 렌더러의 마지막 볼륨 상태입니다. 렌더 스레드 하나가 쓰고(`publishMainVolumeState`) 게임 스레드가 읽는다 — 값 하나라 원자 변수로 둔다.
            /** @brief 상태입니다 — 엔진 범위의 `FrameFogVolumeSubsystem` 가 든다. */
            static std::atomic<uint8>& lastMainVolumeState();
        };
    } // namespace

    /**
     * @class FrameFogVolumeSubsystem
     * @brief 주 렌더러의 마지막 볼륨 안개 상태(렌더 스레드가 쓰고 게임 스레드가 읽는다) — 예전 함수 정적(감춘 싱글턴)을 엔진 범위 서브시스템이 든다. 엔진을 다시 세우면 새로 선다.
     */
    class FrameFogVolumeSubsystem final : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "FrameFogVolumeSubsystem";

        FrameFogVolumeSubsystem()
            : _state{ static_cast<uint8>( FogVolumeState::NoFog ) }
        {
        }

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /** @brief 든 상태입니다. */
        std::atomic<uint8>& getState() { return _state; }

    private:
        std::atomic<uint8> _state;

        SW_SUBSYSTEM_SLOT( FrameFogVolumeSubsystem, Required );
    };

    std::atomic<uint8>& FrameFogInternal::lastMainVolumeState()
    {
        return engine::getSubsystem<FrameFogVolumeSubsystem>().getState();
    }

    void FrameFog::applyFrameFog( bool bHasFog, const FogSettings& fog )
    {
        // 셰이더 상수 배치는 FogSettings 머리 주석이 정본이다(fog.hlsl 이 같은 순서로 읽는다).
        _bHasFrameFog = bHasFog ? SW_TRUE : SW_FALSE;
        if ( bHasFog == false )
        {
            _frameFog    = FrameFogState{};
            _volumeState = FogVolumeState::NoFog;
            return;
        }
        // 방향광 산란 세기가 0 이면 색도 0 으로 보내 셰이더가 분기 없이 더하게 한다.
        const float32 inscatterScale = MathUtil::max( fog._inscatterIntensity, 0.0f );
        _frameFog._colorDensity      = float4{ fog._color._x, fog._color._y, fog._color._z, MathUtil::max( fog._density, 0.0f ) };
        _frameFog._heightParams      = float4{ MathUtil::max( fog._heightFalloff, 0.0f ), fog._baseHeight, MathUtil::max( fog._startDistance, 0.0f ), MathUtil::saturate( fog._maxOpacity ) };
        _frameFog._inscatter         = float4{ fog._inscatterColor._x * inscatterScale, fog._inscatterColor._y * inscatterScale, fog._inscatterColor._z * inscatterScale,
                                       MathUtil::max( fog._inscatterExponent, 1.0f ) };
        // 볼륨은 froxel 패스가 돈 뷰에서만 켠다(executeFogPass 가 x 를 정한다). 물속 안개는 볼륨이 없다.
        const bool bVolumetric        = fog._bVolumetric && fog._bUnderwater == false;
        _frameFog._volumeParams       = float4{ 0.0f, MathUtil::max( fog._volumeDistance, 1.0f ), MathUtil::max( fog._scattering, 0.0f ), MathUtil::clamp( fog._anisotropy, -0.95f, 0.95f ) };
        _frameFog._bVolumetric        = bVolumetric ? SW_TRUE : SW_FALSE;
        _frameFog._bVolumetricShadows = fog._bVolumetricShadows ? SW_TRUE : SW_FALSE;
        if ( fog._bUnderwater )
            _volumeState = FogVolumeState::Underwater;
        else if ( fog._bVolumetric == false )
            _volumeState = FogVolumeState::Disabled;
        else
            _volumeState = FogVolumeState::Active; // 준비(`prepareVolumetricFog`)가 못 켜면 그 이유로 바꾼다
    }

    void FrameFog::prepareVolumetricFog( bool bHasDevice, bool bPipelineReady, const VolumetricFogSettings& config )
    {
        _historyWeight     = config._historyWeight;
        _shadowSampleCount = _frameFog._bVolumetricShadows == SW_TRUE ? config._shadowSampleCount : 0u;
        if ( needsVolume() == false )
            return; // 이유(안개 없음 · 꺼짐 · 물속)는 `applyFrameFog` 가 정했다
        if ( config._bVolumetric == false )
        {
            _volumeState = FogVolumeState::Disabled; // 플랫폼 · 품질 층이 일부러 껐다(모바일 계열에는 froxel 패스가 없다)
            return;
        }
        if ( bHasDevice == false )
        {
            _volumeState = FogVolumeState::NoDevice;
            return;
        }
        if ( bPipelineReady == false )
        {
            _volumeState = FogVolumeState::MissingPipeline;
            SW_LOG_ERROR_ONCE_ID( "FrameFog.VolumetricFogPass", "Volumetric fog is on but the render pipeline has no VolumetricFog pass or its PSO is missing - the fog is drawn without the light-scattering volume" );
            return;
        }
        _volumeState = FogVolumeState::Active;
    }

    float4 FrameFog::makeTemporalParams( bool bHistoryReadable ) const
    {
        return float4{ bHistoryReadable ? _historyWeight : 0.0f, static_cast<float32>( _shadowSampleCount ), static_cast<float32>( _localVolumeCount ), 0.0f };
    }

    float32 FrameFog::computeHistoryError() const
    {
        if ( _historyFrameCount == 0 )
            return 1.0f;
        return MathUtil::pow( MathUtil::clamp( _historyWeight, 0.0f, 1.0f ), static_cast<float32>( _historyFrameCount - 1u ) );
    }

    float4 FrameFog::makeDebugParams( bool bVolume, const RenderDiagnosticsPolicy& policy )
    {
        const FogDebugView view  = bVolume ? policy._fogDebugView : FogDebugView::None;
        const uint32       slice = MathUtil::min( static_cast<uint32>( policy._fogDebugSlice ), static_cast<uint32>( SW_FOG_VOLUME_DIM_Z ) - 1 );
        return float4{ static_cast<float32>( view ), static_cast<float32>( slice ), FrameFogInternal::kCompareSplit, 0.0f };
    }

    FogVolumeState FrameFog::getLastMainVolumeState()
    {
        return static_cast<FogVolumeState>( FrameFogInternal::lastMainVolumeState().load( std::memory_order_relaxed ) );
    }

    void FrameFog::publishMainVolumeState( FogVolumeState state )
    {
        FrameFogInternal::lastMainVolumeState().store( static_cast<uint8>( state ), std::memory_order_relaxed );
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( FrameFogVolumeSubsystem, HostOnly, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( FrameFogVolumeSubsystem ) );
} // namespace sw
