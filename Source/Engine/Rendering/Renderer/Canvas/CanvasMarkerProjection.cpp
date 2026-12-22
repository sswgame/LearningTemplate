#include "pch.h"

#include "Engine/Rendering/Renderer/Canvas/CanvasMarkerProjection.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/BitUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/Debug/GPUMessageChannel.h"
#include "Engine/Rendering/Graphics/RHI/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Canvas/CanvasQuadBuffer.h"

namespace sw
{
    namespace
    {
        struct CanvasMarkerProjectionInternal
        {
            /** @brief 마커 투영 컴퓨트의 입력 행 배치입니다. 값은 canvas_marker.hlsl 과 함께 binding_slots.hlsli 12 절에서 읽는다(numthreads 는 셰이더 쪽). */
            static constexpr uint32 kRowViewProjection = SW_CANVAS_MARKER_ROW_VIEW_PROJECTION;
            static constexpr uint32 kRowCamera         = SW_CANVAS_MARKER_ROW_CAMERA;
            static constexpr uint32 kRowViewport       = SW_CANVAS_MARKER_ROW_VIEWPORT;
            static constexpr uint32 kRowLimits         = SW_CANVAS_MARKER_ROW_LIMITS;
            static constexpr uint32 kRowFirstMarker    = SW_CANVAS_MARKER_ROW_FIRST_MARKER;
            static constexpr uint32 kMarkerRowCount    = SW_CANVAS_MARKER_ROW_COUNT;
            static constexpr uint32 kMarkerFlagActive  = SW_CANVAS_MARKER_FLAG_ACTIVE;
            /** @brief 셰이더 행에 쓰는 "인스턴스 칸 없음" 비트입니다(canvas_marker.hlsl 이 이 값이면 월드 점을 쓴다). */
            static constexpr uint32 kNoInstanceSlot = constant::invalid_index::kUint32;
        };
    } // namespace
} // namespace sw

namespace sw
{
    CanvasMarkerProjection::CanvasMarkerProjection()
        : _listMarkerRowScratch{}
        , _markerRowBuffer{}
        , _markerCount{ 0 }
        , _bMarkerReadsInstances{ SW_FALSE }
    {
    }

    CanvasMarkerProjection::~CanvasMarkerProjection() = default;

    void CanvasMarkerProjection::prepare( const RHIUploadPhase& phase, const CanvasFrameData& frame )
    {
        IRHIDevice& device     = phase.getDevice();
        using Internal         = CanvasMarkerProjectionInternal;
        _markerCount           = 0;
        _bMarkerReadsInstances = SW_FALSE;
        if ( frame._listMarker.empty() )
            return;
        // 입력 행 배치는 canvas_marker.hlsl 의 kRow* 와 1:1 이다(뷰 · 투영 4행 · 카메라 · 뷰포트 · 한계 · 여백 1행 뒤에 마커마다 두 행).
        const CanvasMarkerView& view        = frame._markerView;
        const uint32            markerCount = static_cast<uint32>( frame._listMarker.size() );
        const uint32            rowCount    = Internal::kRowFirstMarker + markerCount * Internal::kMarkerRowCount;
        _listMarkerRowScratch.assign( rowCount, float4{} );
        const float32* pMatrix = view._viewProjection.data(); // 행 우선 16 개 — 행 벡터 규약 그대로 올린다(셰이더가 행 곱으로 푼다)
        for ( uint32 row = 0; row < 4; ++row )
        {
            _listMarkerRowScratch[Internal::kRowViewProjection + row] = float4{ pMatrix[static_cast<size_t>( row ) * 4], pMatrix[static_cast<size_t>( row ) * 4 + 1], pMatrix[static_cast<size_t>( row ) * 4 + 2], pMatrix[static_cast<size_t>( row ) * 4 + 3] };
        }
        _listMarkerRowScratch[Internal::kRowCamera]   = float4{ view._cameraPosition._x, view._cameraPosition._y, view._cameraPosition._z, BitUtil::bitsToFloat( markerCount ) };
        _listMarkerRowScratch[Internal::kRowViewport] = float4{ view._viewportSize._x, view._viewportSize._y, view._uiScale, view._edgeMargin };
        _listMarkerRowScratch[Internal::kRowLimits]   = float4{ view._minClipW, view._minDistanceScale, view._maxDistanceScale, 0.0f };
        bool bAnyInstanceSlot                         = false;
        for ( uint32 index = 0; index < markerCount; ++index )
        {
            const CanvasMarkerRecord& record = frame._listMarker[index];
            const uint32              rowAt  = Internal::kRowFirstMarker + index * Internal::kMarkerRowCount;
            const uint32              bits   = record._flags | ( record._bActive != 0 ? Internal::kMarkerFlagActive : 0u );
            _listMarkerRowScratch[rowAt]     = float4{ record._worldPosition._x, record._worldPosition._y, record._worldPosition._z, record._maxDistance };
            _listMarkerRowScratch[rowAt + 1] = float4{ record._screenOffset._x, record._screenOffset._y, record._referenceDistance, BitUtil::bitsToFloat( bits ) };
            _listMarkerRowScratch[rowAt + 2] = float4{ record._worldOffset._x, record._worldOffset._y, record._worldOffset._z, BitUtil::bitsToFloat( record._instanceSlot.value_or( Internal::kNoInstanceSlot ) ) };
            bAnyInstanceSlot                 = bAnyInstanceSlot || record._instanceSlot.has_value();
        }
        if ( _markerRowBuffer.ensureCapacity( &device, sizeof( float4 ), rowCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
        {
            SW_LOG_ERROR_ID( "Canvas.FailedCreateCanvasMarker", "Failed to create the canvas marker input buffer (%# rows) - GPU-projected markers are not placed", rowCount );
            return;
        }
        (void)_markerRowBuffer.upload( phase, _listMarkerRowScratch.data(), rowCount * static_cast<uint32>( sizeof( float4 ) ) ); // 프레임마다 통째로 올린다
        _markerCount           = markerCount;
        _bMarkerReadsInstances = bAnyInstanceSlot;
    }

    void CanvasMarkerProjection::record( IRHIPassCommandList& cmd, const CanvasQuadBuffer& quadBuffer, const ComputePipeline& pipeline, RHIBufferHandle instanceBuffer,
                                         RHIBufferSRVIndex instanceSRV, RHIBufferSRVIndex placeholderSRV, const GPUMessageChannel& messages, bool bShowInstanceSlots ) const
    {
        if ( _markerCount == 0 )
            return;
        if ( pipeline.isValid() == false )
        {
            // 셰이더가 쿠킹되지 않았거나 컴퓨트 능력이 없는 백엔드다. CPU 투영으로 대신하지 않는다 — 켜진 마커의 앵커 배율은 CPU 가 0 으로 올렸으므로 그려지지 않는다.
            SW_LOG_ERROR_ONCE_ID( "Canvas.CanvasMarkerProjectionCompute", "The canvas marker projection compute PSO is missing (shader not cooked or no compute support) - GPU-projected markers are not drawn" );
            return;
        }
        const RHIStructuredBuffer& quads      = quadBuffer.getSlot();
        const bool                 bNoQuadUAV = quads.isValid() == false || quads._uav == kInvalidDescriptorIndex;
        if ( bNoQuadUAV || _markerRowBuffer.isValid() == false )
        {
            SW_LOG_ERROR_ONCE_ID( "Canvas.CanvasQuadBufferNo", "The canvas quad buffer has no UAV for the marker projection - GPU-projected markers are not drawn" );
            return;
        }
        // 인스턴스 칸을 읽는 마커가 있으면 GPUScene 인스턴스 버퍼(컬링 · 인스턴스 애니메이션이 이미 끝났다)를 읽는다. 읽을 버퍼가 없으면 칸을 해석할 수 없으므로 멈춘다.
        const bool bNoInstances = instanceBuffer == nullptr || instanceSRV == kInvalidDescriptorIndex;
        if ( _bMarkerReadsInstances && bNoInstances )
        {
            SW_LOG_ERROR_ONCE_ID( "Canvas.GPUProjectedMarkersReference", "GPU-projected markers reference GPUScene instances but the instance buffer is not available - the markers are not placed" );
            return;
        }
        SW_PROFILE_SCOPE( "RT.Canvas.MarkerProject" );
        // 앵커 원소는 사각형 버퍼의 맨 앞이다. 쓰기 앞 UAV · 캔버스 그리기 앞 셰이더 읽기 · 인스턴스 버퍼 읽기는 프레임 그래프가 낸다
        // (`CanvasMarkers` · `InstanceBuffer` — `FramePassRecorder::beginFrame` 이 등록한다. 인스턴스 버퍼는 쓰는 패스가 없는 프레임에 셰이더 읽기로 쉰다).
        ComputeShaderParameters<CanvasMarkerShader> parameters;
        parameters.set( CanvasMarkerShader::MarkerRows, _markerRowBuffer._srv );
        parameters.set( CanvasMarkerShader::MarkerInstances, _bMarkerReadsInstances ? instanceSRV : placeholderSRV );
        parameters.set( CanvasMarkerShader::Quads, quads._uav );
        parameters.set( CanvasMarkerShader::GPUMessages, messages.getComputeUAV() ); // 메시지 변형 PSO 일 때만 셰이더가 읽는다
        if ( parameters.apply( cmd, pipeline ) == false )
            return;
        // 루트 상수 하나(canvas_marker.hlsl g_MarkerDebugMode) — 1 이면 앵커의 네 번째 값에 인스턴스 칸 유무 코드를 쓴다(보기 모드 MarkerSlots).
        const uint32 debugMode = bShowInstanceSlots ? 1u : 0u;
        static_assert( sizeof( debugMode ) == shaderslot::GPUStructSize::findBytes( "engine/shaders/canvas_marker.hlsl", shaderslot::cbname::kRootConstants ),
                       "canvas_marker.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kGPUStructSizes)" );
        cmd.setComputeRootConstants( 1, &debugMode, 0 );
        cmd.dispatchThreads( _markerCount, 1, 1 );
    }

    void CanvasMarkerProjection::release( IRHIDevice* pDevice )
    {
        _markerRowBuffer.release( pDevice );
        _markerCount = 0;
    }
} // namespace sw
