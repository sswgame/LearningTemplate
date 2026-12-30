#include "pch.h"

#include "Dev/Engine/Rendering/Graphics/RHI/RHIComputeBindingLog.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessRegistry.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRecordingBindings.h"
#include "Engine/Rendering/Graphics/RHI/IRHIUsageSink.h"

namespace sw
{
    namespace
    {
        RHIComputeBindingLog s_computeBindingLog;

        /** @class RHIUsageSink @brief 디스패치는 바인딩 기록에, bindless 점유는 프로파일 카운터에 적습니다. */
        class RHIUsageSink final : public IRHIUsageSink
        {
        public:
            void onComputeDispatch( const IRHIDevice& device, const RHIRecordingBindings& bindings ) const override { s_computeBindingLog.recordDispatch( device, bindings ); }

            // 공간별 산 번호 수와 최고 수다(디스크립터 배열 크기를 정할 근거). 언리얼 D3D12 bindless 힙의 할당 수 stat 자리다(기억에 의존한 비교).
            void onFrameBindlessOccupancy( const RHIBindlessSpaceOccupancy& occupancy ) const override
            {
                SW_PROFILE_COUNT( "RT.Bindless.liveTextures", occupancy._texture._live );
                SW_PROFILE_COUNT( "RT.Bindless.peakTextures", occupancy._texture._peak );
                SW_PROFILE_COUNT( "RT.Bindless.liveBuffers", occupancy._buffer._live );
                SW_PROFILE_COUNT( "RT.Bindless.peakBuffers", occupancy._buffer._peak );
                SW_PROFILE_COUNT( "RT.Bindless.liveUAVs", occupancy._uav._live );
                SW_PROFILE_COUNT( "RT.Bindless.peakUAVs", occupancy._uav._peak );
            }
        };

        const RHIUsageSink                                                    s_rhiUsageSink{};
        const EngineDevRegistration<&EngineDevTable::_rhiUsage>::AutoRegister s_rhiUsageSinkAutoRegister{ &s_rhiUsageSink };
    } // namespace

    RHIComputeBindingLog& RHIComputeBindingLog::get()
    {
        return s_computeBindingLog;
    }

    void RHIComputeBindingLog::setDevice( const IRHIDevice* pDevice )
    {
        if ( _pDevice.exchange( pDevice, std::memory_order_relaxed ) == pDevice )
            return;
        scoped_lock<mutex> lock{ _mutex };
        _mapBinding.clear();
    }

    void RHIComputeBindingLog::recordDispatch( const IRHIDevice& device, const RHIRecordingBindings& bindings )
    {
        const bool bRecorded = _pDevice.load( std::memory_order_relaxed ) == &device && bindings._computePSO != nullptr;
        if ( bRecorded == false )
            return;
        const RHIShaderSlots& slots = bindings.getSlots( RHIBindPoint::Compute );
        scoped_lock<mutex>    lock{ _mutex };
        for ( const RHIShaderSlotType type : { RHIShaderSlotType::ShaderResource, RHIShaderSlotType::UnorderedAccess } )
        {
            for ( uint32 slot = 0; slot < RHIShaderSlots::kShaderResourceCount; ++slot ) // 걸린 칸만 있다 — u 는 t 보다 좁다
            {
                if ( slots.isBound( type, slot ) )
                    _mapBinding.insert_or_assign( makeKey( slots.get( type, slot ), type == RHIShaderSlotType::UnorderedAccess ), Binding{ bindings._computePSO, slot } );
            }
        }
    }

    optional<RHIComputeBindingLog::Binding> RHIComputeBindingLog::find( RHIDescriptorIndex index, bool bUAV ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        const auto         it = _mapBinding.find( makeKey( index, bUAV ) );
        if ( it == _mapBinding.end() )
            return nullopt;
        return it->second;
    }
} // namespace sw
