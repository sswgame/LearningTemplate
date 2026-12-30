/**
 * @file FrameFog.cpp
 * @brief 안개 상수와 볼륨 안개(froxel)의 상태 · 상수입니다. 안개 패스와 froxel 패스 둘은 렌더러의 패스 실행이 그린다(`executeFogPass`(FogPassExecutor.cpp) · `executeVolumetricFogPass`).
 * @details 안개는 장면 깊이로 시선 위 광학 두께를 구해 이미 칠한 색 위에 블렌드한다(fog.hlsl). 볼륨 안개를 켜면 주 시점의 뷰 그래프에서 그림자 패스 뒤에
 *          froxel 주입(volumetric_fog.hlsl)이 froxel 마다 빛 산란을 구해 지난 기록과 섞고, 누적 패스가 깊이 방향으로 더해 고정 크기 첨부(FogVolume)에 쓴다. 안개 패스가 그것을 읽는다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameFog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Environment/Fog/FogSettings.h"
#include "Engine/World/Environment/Fog/LocalFogVolumeComponent.h"
#include "Engine/World/Physics/Smoke/SmokeHole.h"

namespace sw
{
    namespace
    {
        struct FrameFogInternal
        {
            static constexpr float32 kMaxAnisotropy = 0.95f; ///< 위상 함수가 ±1 에서 발산한다

            /// 비교 보기의 경계(화면 uv.x)입니다 — 화면 반이다(언리얼 분할 비교와 같이 가운데).
            static constexpr float32 kCompareSplit = 0.5f;
            /// 주 렌더러의 마지막 볼륨 상태입니다. 렌더 스레드 하나가 쓰고(`publishMainVolumeState`) 게임 스레드가 읽는다. 엔진 범위의 `FrameFogVolumeSubsystem` 가 든다.
            static atomic<FogVolumeState>& lastMainVolumeState();
        };
    } // namespace

    /**
     * @class FrameFogVolumeSubsystem
     * @brief 주 렌더러의 마지막 볼륨 안개 상태(렌더 스레드가 쓰고 게임 스레드가 읽는다) — 예전 함수 정적(감춘 싱글턴)을 엔진 범위 서브시스템이 든다. 엔진을 다시 세우면 새로 선다.
     */
    class FrameFogVolumeSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "FrameFogVolumeSubsystem", MemoryTag::RenderCPU );

        FrameFogVolumeSubsystem()
            : _state{ FogVolumeState::NoFog }
        {
        }

        /** @brief 든 상태입니다. */
        atomic<FogVolumeState>& getState() { return _state; }

    private:
        atomic<FogVolumeState> _state;

        SW_SUBSYSTEM_SLOT( FrameFogVolumeSubsystem, Required, HostOnly );
    };

    atomic<FogVolumeState>& FrameFogInternal::lastMainVolumeState()
    {
        return engine::EngineScopeUtil::getSubsystem<FrameFogVolumeSubsystem>().getState();
    }

    void FrameFog::applyFrameFog( bool bHasFog, const FogSettings& fog )
    {
        // 셰이더 상수 배치는 FogSettings 머리 주석이 정본이다(fog.hlsl 이 같은 순서로 읽는다).
        _bHasFrameFog = bHasFog ? SW_TRUE : SW_FALSE;
        if ( bHasFog == false )
        {
            _frameFog    = State{};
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
        _frameFog._volumeParams       = float4{ 0.0f, MathUtil::max( fog._volumeDistance, 1.0f ), MathUtil::max( fog._scattering, 0.0f ), MathUtil::clamp( fog._anisotropy, -FrameFogInternal::kMaxAnisotropy, FrameFogInternal::kMaxAnisotropy ) };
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

    void FrameFog::uploadLocalVolumes( const RHIUploadPhase& phase, const vector<LocalFogVolumeDrawData>& listVolume, vector<SmokeHoleDrawData>& inoutListHole, const float4x4& mainViewProj, uint32 maxCount )
    {
        // 상자 꼭짓점 여덟을 주 시점에 투영한 화면 사각형으로 거른다 — froxel 은 자기 칸이 사각형 밖이면 상자를 보지 않는다(라이트 그리드 대신 쓰는 간단한 화면 거르기).
        _listUploadScratch.clear();
        _localVolumeCount = 0;
        _smokeHoleCount   = 0;
        if ( _volumeState != FogVolumeState::Active )
            return;
        for ( const LocalFogVolumeDrawData& volume : listVolume )
        {
            if ( volume._density <= 0.0f )
                continue;
            float2 rectMin{ 1.0f, 1.0f };
            float2 rectMax{ 0.0f, 0.0f };
            bool   bBehind = false;
            for ( uint32 corner = 0; corner < 8u; ++corner )
            {
                const float4 local{ ( corner & 1u ) != 0 ? 0.5f : -0.5f, ( corner & 2u ) != 0 ? 0.5f : -0.5f, ( corner & 4u ) != 0 ? 0.5f : -0.5f, 1.0f };
                const float4 clip = float4::transform( float4::transform( local, volume._world ), mainViewProj );
                if ( clip._w <= MathUtil::kEpsilon )
                {
                    bBehind = true; // 카메라 면을 넘은 상자 — 화면 전체로 둔다
                    break;
                }
                const float2 uv{ clip._x / clip._w * 0.5f + 0.5f, clip._y / clip._w * -0.5f + 0.5f };
                rectMin = float2{ MathUtil::min( rectMin._x, uv._x ), MathUtil::min( rectMin._y, uv._y ) };
                rectMax = float2{ MathUtil::max( rectMax._x, uv._x ), MathUtil::max( rectMax._y, uv._y ) };
            }
            if ( bBehind )
            {
                rectMin = float2{ 0.0f, 0.0f };
                rectMax = float2{ 1.0f, 1.0f };
            }
            const bool bOffScreen = rectMax._x < 0.0f || rectMax._y < 0.0f || rectMin._x > 1.0f || rectMin._y > 1.0f;
            if ( bOffScreen )
                continue; // 화면 밖
            if ( _listUploadScratch.size() >= maxCount )
            {
                SW_LOG_WARNING_ONCE_ID( "FrameRenderer.LocalFogVolumeLimit", "More than %# local fog volumes are on screen - the rest are not drawn (EngineConfig _render._volumetricFog._maxLocalVolumeCount)", maxCount );
                break;
            }
            GPULocalFogVolume& element = _listUploadScratch.emplace_back();
            element._worldToLocal      = volume._worldToLocal;
            element._colorDensity      = float4{ volume._color._x, volume._color._y, volume._color._z, volume._density };
            element._heightParams      = float4{ volume._heightFalloff, volume._height, volume._bSmoke == SW_TRUE ? 1.0f : 0.0f, 0.0f };
            element._screenRect        = float4{ rectMin._x, rectMin._y, rectMax._x, rectMax._y };
        }
        // 연막 구멍은 볼륨 원소 뒤에 잇는다(바인딩을 늘리지 않는다). 상한을 넘으면 옅어진(오래된) 것부터 버린다.
        const uint32 volumeCount = static_cast<uint32>( _listUploadScratch.size() );
        if ( inoutListHole.size() > kMaxSmokeHoleCount )
        {
            VectorUtil::sort<SortStability::Stable>( inoutListHole, []( const SmokeHoleDrawData& left, const SmokeHoleDrawData& right )
            { return left._strength > right._strength; } );
            inoutListHole.resize( kMaxSmokeHoleCount );
        }
        for ( uint32 index = 0; volumeCount > 0 && index < static_cast<uint32>( inoutListHole.size() ); ++index )
        {
            const SmokeHoleDrawData& hole    = inoutListHole[index];
            GPULocalFogVolume&       element = _listUploadScratch.emplace_back();
            element._colorDensity            = float4{ hole._start._x, hole._start._y, hole._start._z, hole._radius };
            element._heightParams            = float4{ hole._end._x, hole._end._y, hole._end._z, hole._strength };
        }
        // 볼륨이 없어도 원소 하나짜리 버퍼를 둔다 — froxel 주입 PSO 가 늘 t11 을 선언하므로 걸 것이 있어야 한다(수가 0 이라 셰이더는 읽지 않는다).
        const uint32     count   = static_cast<uint32>( _listUploadScratch.size() );
        constexpr uint32 kStride = static_cast<uint32>( sizeof( GPULocalFogVolume ) );
        if ( _volumeBuffer.ensureCapacity( &phase.getDevice(), kStride, MathUtil::max( count, 1u ), kRHIStructuredReadUsage, true, false, nullptr ) == false )
            return; // ensureCapacity 가 오류를 남겼다 — 지역 볼륨 없이 그린다
        if ( count == 0 )
            return;
        // 못 올렸으면 이번 프레임은 지역 볼륨 없이 그린다. 다음 프레임이 다시 낸다.
        if ( _volumeBuffer.upload( phase, _listUploadScratch.data(), count * kStride ) == RHISubmitResult::Accepted )
        {
            _localVolumeCount = volumeCount;
            _smokeHoleCount   = count - volumeCount;
        }
    }

    void FrameFog::release( IRHIDevice* pDevice )
    {
        _volumeBuffer.release( pDevice );
    }

    float4 FrameFog::makeTemporalParams( bool bHistoryReadable ) const
    {
        return float4{ bHistoryReadable ? _historyWeight : 0.0f, static_cast<float32>( _shadowSampleCount ), static_cast<float32>( _localVolumeCount ), static_cast<float32>( _smokeHoleCount ) };
    }

    float4 FrameFog::makeDebugParams( bool bVolume, const RenderDiagnosticsPolicy& policy )
    {
        const FogDebugView view  = bVolume ? policy._fogDebugView : FogDebugView::None;
        const uint32       slice = MathUtil::min( static_cast<uint32>( policy._fogDebugSlice ), static_cast<uint32>( SW_FOG_VOLUME_DIM_Z ) - 1 );
        return float4{ static_cast<float32>( view ), static_cast<float32>( slice ), FrameFogInternal::kCompareSplit, 0.0f };
    }

    FogVolumeState FrameFog::getLastMainVolumeState()
    {
        return FrameFogInternal::lastMainVolumeState().load( std::memory_order_relaxed );
    }

    void FrameFog::publishMainVolumeState( FogVolumeState state )
    {
        FrameFogInternal::lastMainVolumeState().store( state, std::memory_order_relaxed );
    }

    SW_ENGINE_SUBSYSTEM( FrameFogVolumeSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
