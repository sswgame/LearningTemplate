#include "pch.h"

#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct RenderDebugRegistrySubsystemInternal
        {
            /** @brief 걸린 개발 검사 만들기 함수입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getDebugChecksTarget, build::PresentInDev<unique_ptr<IRenderDebugHook>()>, "RenderDebugChecks" )

                /** @brief 바인딩 종류의 HLSL 레지스터 글자입니다(b 상수 · t 읽기 · u 읽고 쓰기 · s 샘플러). */
                static const utf8* getRegisterLetter( ShaderBindingType type )
            {
                switch ( type )
                {
                    case ShaderBindingType::ConstantBuffer:
                        return "b";
                    case ShaderBindingType::Texture:
                    case ShaderBindingType::StructuredBuffer:
                        return "t";
                    case ShaderBindingType::RwStructuredBuffer:
                    case ShaderBindingType::RwTexture:
                        return "u";
                    case ShaderBindingType::Sampler:
                        return "s";
                    case ShaderBindingType::Unknown:
                    case ShaderBindingType::Count:
                        break;
                }
                return "?";
            }

            /** @brief 멤버(이름 · 형식 · 오프셋) 한 줄을 들여 적습니다. */
            static void appendMembers( const vector<ShaderVariableInfo>& listMember, vector<string>& outList )
            {
                for ( const ShaderVariableInfo& member : listMember )
                {
                    StringBuilder<constant::buffer::kMax256> line;
                    line.appendFormat( "    %# %# @%#", member._name.c_str(), member.describeType().c_str(), member._offset );
                    outList.emplace_back( line.view() );
                }
            }

            /** @brief PSO 바인딩 레이아웃을 한 줄씩 글로 옮깁니다(`FrameDebugDrawEvent::_pListBinding`). */
            static void describeBindings( const ShaderBindingLayout& layout, vector<string>& outList )
            {
                for ( const ShaderBindingSlot& slot : layout.getSlots() )
                {
                    StringBuilder<constant::buffer::kMax256> line;
                    line.appendFormat( "%#%# space%# %# %#", RenderDebugRegistrySubsystemInternal::getRegisterLetter( slot._type ), slot._registerIndex, slot._space, slot._name.c_str(),
                                       EnumNameCache::getEnumName( slot._type ) );
                    if ( slot._type == ShaderBindingType::ConstantBuffer )
                        line.appendFormat( " %# B", slot._cbTotalSize );
                    else if ( slot._elementStride > 0 )
                        line.appendFormat( " stride %#", slot._elementStride );
                    if ( slot._arrayCount > 1 )
                        line.appendFormat( " [%#]", slot._arrayCount );
                    outList.emplace_back( line.view() );
                    RenderDebugRegistrySubsystemInternal::appendMembers( slot._type == ShaderBindingType::ConstantBuffer ? slot._listCbMember : slot._listElementMember, outList );
                }
            }
        };
    } // namespace

    RenderDebugRegistrySubsystem::RHIContractCheckRequest::~RHIContractCheckRequest()
    {
        (void)take(); // 꺼내지 않은 요청을 놓는다
    }

    void RenderDebugRegistrySubsystem::RHIContractCheckRequest::request( unique_ptr<RHICompiledGraphicsStages> stages )
    {
        const unique_ptr<RHICompiledGraphicsStages> previous{ _pStages.exchange( stages.release(), std::memory_order_acq_rel ) }; // 꺼내지 않은 앞 요청을 놓는다
    }

    unique_ptr<RHICompiledGraphicsStages> RenderDebugRegistrySubsystem::RHIContractCheckRequest::take()
    {
        return unique_ptr<RHICompiledGraphicsStages>{ _pStages.exchange( nullptr, std::memory_order_acq_rel ) };
    }

    void RenderDebugRegistrySubsystem::FrameRecording::begin( const FrameDebuggerSettings& settings, const vector<hashed_string>& listPassOrder )
    {
        _settings = settings;
        _mapPass.clear();
        _mapMesh.clear();
        _mapMaterial.clear();
        for ( uint32& count : _arrGroupBreak )
        {
            count = 0;
        }
        _mapPSOBinding.clear();
        _listEvent.clear();
        _drawCount       = 0;
        _triangleCount   = 0;
        _shadowViewCount = 0;
        _stopOrder       = nullopt;
        if ( settings._bEnabled == SW_FALSE )
            return;
        for ( uint32 order = 0; order < static_cast<uint32>( listPassOrder.size() ); ++order )
        {
            _mapPass[listPassOrder[order]]._order = order;
            if ( string_view{ listPassOrder[order].c_str() } == settings._stopPass )
                _stopOrder = order;
        }
    }

    bool RenderDebugRegistrySubsystem::FrameRecording::recordDraw( const hashed_string& passName, uint64 pso, const ShaderBindingLayout* pLayout, uint32 indexCount, uint32 groupCount, uint64 triangleCount )
    {
        PassFrame&             pass      = _mapPass[passName];
        const uint32           drawIndex = pass._drawCount++;
        const optional<uint32> passOrder = pass._order;
        const bool             bAllowed  = _settings._bEnabled == SW_FALSE || _stopOrder.has_value() == false ||
                                           isPastStop( passOrder, drawIndex, *_stopOrder, _settings._stopDraw ) == false;
        if ( bAllowed )
        {
            ++_drawCount;
            _triangleCount += triangleCount;
            ++pass._issuedCount;
            pass._triangleCount += triangleCount;
        }
        if ( _settings._bEnabled == SW_FALSE )
            return bAllowed;

        FrameDebugDrawEvent event{};
        event._passName      = passName.c_str();
        event._pso           = pso;
        event._triangleCount = triangleCount;
        event._drawIndex     = drawIndex;
        event._passOrder     = passOrder.value_or( MathUtil::kMaxUInt32 );
        event._indexCount    = indexCount;
        event._groupCount    = groupCount;
        event._bSkipped      = bAllowed ? SW_FALSE : SW_TRUE;
        if ( pLayout != nullptr )
        {
            // 같은 PSO 의 드로우가 많다 — 바인딩 글은 프레임 안에서 PSO 마다 한 번 만든다.
            auto it = _mapPSOBinding.find( pso );
            if ( it == _mapPSOBinding.end() )
            {
                vector<string> listBinding;
                RenderDebugRegistrySubsystemInternal::describeBindings( *pLayout, listBinding );
                it = _mapPSOBinding.emplace( pso, sw::make_shared<const vector<string>>( std::move( listBinding ) ) ).first;
            }
            event._pListBinding = it->second;
        }
        _listEvent.push_back( std::move( event ) );
        return bAllowed;
    }

    void RenderDebugRegistrySubsystem::FrameRecording::recordBatch( uint64 meshHash, string_view meshName, string_view materialName, uint64 triangleCount )
    {
        RenderBatchStats& mesh = _mapMesh[meshHash];
        if ( mesh._batchCount == 0 )
            mesh._name = meshName.empty() ? string( "(generated)" ) : string( meshName );
        ++mesh._batchCount;
        mesh._triangleCount += triangleCount;
        RenderBatchStats& material = _mapMaterial[hashed_string( materialName )];
        if ( material._batchCount == 0 )
            material._name = string( materialName );
        ++material._batchCount;
        material._triangleCount += triangleCount;
    }

    RenderFrameStats RenderDebugRegistrySubsystem::FrameRecording::makeStats() const
    {
        RenderFrameStats stats{};
        stats._drawCount       = _drawCount;
        stats._triangleCount   = _triangleCount;
        stats._shadowViewCount = _shadowViewCount;
        for ( const auto& [passName, pass] : _mapPass )
        {
            if ( pass._issuedCount > 0 )
                stats._listPass.push_back( RenderFrameStats::PassStats{ passName.c_str(), pass._issuedCount, pass._triangleCount } );
        }
        for ( const auto& [meshHash, mesh] : _mapMesh )
        {
            stats._listMesh.push_back( mesh );
        }
        for ( const auto& [materialName, material] : _mapMaterial )
        {
            stats._listMaterial.push_back( material );
        }
        for ( uint32 reason = 0; reason < static_cast<uint32>( DrawGroupBreak::Count ); ++reason )
        {
            stats._arrGroupBreak[reason] = _arrGroupBreak[reason];
        }
        VectorUtil::sort( stats._listPass, []( const RenderFrameStats::PassStats& lhs, const RenderFrameStats::PassStats& rhs )
        { return lhs._triangleCount != rhs._triangleCount ? lhs._triangleCount > rhs._triangleCount : lhs._passName < rhs._passName; } );
        const auto heavierFirst = []( const RenderBatchStats& lhs, const RenderBatchStats& rhs )
        { return lhs._triangleCount != rhs._triangleCount ? lhs._triangleCount > rhs._triangleCount : lhs._name < rhs._name; };
        VectorUtil::sort( stats._listMesh, heavierFirst );
        VectorUtil::sort( stats._listMaterial, heavierFirst );
        return stats;
    }

    bool RenderDebugRegistrySubsystem::FrameRecording::takeEvents( vector<FrameDebugDrawEvent>& outListEvent )
    {
        if ( _settings._bEnabled == SW_FALSE )
            return false;
        outListEvent = std::move( _listEvent );
        _listEvent.clear();
        // 병렬 기록 워커가 패스마다 따로 적었다 — 실행 순서 · 패스 안 번호로 다시 줄 세운다(그래프에 없는 패스는 끝).
        VectorUtil::sort<SortStability::Stable>( outListEvent, []( const FrameDebugDrawEvent& lhs, const FrameDebugDrawEvent& rhs )
        { return lhs._passOrder != rhs._passOrder ? lhs._passOrder < rhs._passOrder : lhs._drawIndex < rhs._drawIndex; } );
        return true;
    }

    void RenderDebugRegistrySubsystem::publishGraphs( vector<RenderGraphSnapshot> listGraph )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _listGraph = std::move( listGraph );
        }
        _graphSerial.fetch_add( 1, std::memory_order_release );
    }

    void RenderDebugRegistrySubsystem::copyGraphs( vector<RenderGraphSnapshot>& outList ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outList = _listGraph;
    }

    void RenderDebugRegistrySubsystem::setFrameDebugger( const FrameDebuggerSettings& settings )
    {
        scoped_lock<mutex> lock{ _mutex };
        _settings.set( settings );
    }

    FrameDebuggerSettings RenderDebugRegistrySubsystem::getFrameDebugger() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _settings.get();
    }

    void RenderDebugRegistrySubsystem::copyDrawEvents( vector<FrameDebugDrawEvent>& outList ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outList = _listEvent;
    }

    RenderFrameStats RenderDebugRegistrySubsystem::getStats() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _stats;
    }

    void RenderDebugRegistrySubsystem::beginFrame( const vector<hashed_string>& listPassOrder )
    {
        const FrameDebuggerSettings settings     = getFrameDebugger();
        const bool                  bStatsWanted = _statsWantedFrames.load( std::memory_order_acquire ) > 0;
        const bool                  bRecording   = settings._bEnabled != SW_FALSE || bStatsWanted;
        {
            scoped_lock<mutex> lock{ _frameMutex };
            _frameRecording.begin( settings, listPassOrder );
        }
        _bRecording.store( bRecording ? SW_TRUE : SW_FALSE, std::memory_order_relaxed );
    }

    bool RenderDebugRegistrySubsystem::isPastStop( optional<uint32> passOrder, uint32 drawIndex, uint32 stopOrder, uint32 stopDraw )
    {
        if ( passOrder.has_value() == false || *passOrder < stopOrder )
            return false;
        return *passOrder > stopOrder || drawIndex > stopDraw;
    }

    bool RenderDebugRegistrySubsystem::recordDraw( const hashed_string& passName, uint64 pso, const ShaderBindingLayout* pLayout, uint32 indexCount, uint32 groupCount, uint64 triangleCount )
    {
        scoped_lock<mutex> lock{ _frameMutex };
        return _frameRecording.recordDraw( passName, pso, pLayout, indexCount, groupCount, triangleCount );
    }

    void RenderDebugRegistrySubsystem::recordBatch( uint64 meshHash, string_view meshName, string_view materialName, uint64 triangleCount )
    {
        scoped_lock<mutex> lock{ _frameMutex };
        _frameRecording.recordBatch( meshHash, meshName, materialName, triangleCount );
    }

    void RenderDebugRegistrySubsystem::recordGroupBreak( DrawGroupBreak reason )
    {
        if ( reason == DrawGroupBreak::None )
            return;
        scoped_lock<mutex> lock{ _frameMutex };
        ++_frameRecording._arrGroupBreak[static_cast<uint32>( reason )];
    }

    void RenderDebugRegistrySubsystem::recordShadowViews( uint32 viewCount )
    {
        scoped_lock<mutex> lock{ _frameMutex };
        _frameRecording._shadowViewCount = viewCount;
    }

    void RenderDebugRegistrySubsystem::endFrame()
    {
        if ( _bRecording.exchange( SW_FALSE, std::memory_order_relaxed ) == SW_FALSE )
            return;
        // 원하던 통계는 남은 프레임을 하나 줄인다(HUD 가 다시 원하지 않으면 멈춘다).
        uint32 wanted = _statsWantedFrames.load( std::memory_order_acquire );
        while ( wanted > 0 && _statsWantedFrames.compare_exchange_weak( wanted, wanted - 1, std::memory_order_acq_rel ) == false )
        {
        }

        vector<FrameDebugDrawEvent> listEvent;
        RenderFrameStats            stats{};
        bool                        bPublishEvents = false;
        {
            scoped_lock<mutex> lock{ _frameMutex };
            stats          = _frameRecording.makeStats();
            bPublishEvents = _frameRecording.takeEvents( listEvent );
        }
        {
            scoped_lock<mutex> lock{ _mutex };
            stats._serial = _stats._serial + 1;
            _stats        = std::move( stats );
            if ( bPublishEvents )
                _listEvent = std::move( listEvent );
        }
        if ( bPublishEvents )
            _drawEventSerial.fetch_add( 1, std::memory_order_release );
    }

    optional<uint32> RenderDebugRegistrySubsystem::findStopEvent( const vector<FrameDebugDrawEvent>& listEvent, const FrameDebuggerSettings& settings )
    {
        for ( uint32 index = 0; index < static_cast<uint32>( listEvent.size() ); ++index )
        {
            if ( listEvent[index]._passName == settings._stopPass && listEvent[index]._drawIndex == settings._stopDraw )
                return index;
        }
        return nullopt;
    }

    FrameDebuggerSettings RenderDebugRegistrySubsystem::stepStop( const vector<FrameDebugDrawEvent>& listEvent, const FrameDebuggerSettings& current, int32 delta )
    {
        if ( listEvent.empty() )
            return current;
        const int32            lastIndex = static_cast<int32>( listEvent.size() ) - 1;
        const optional<uint32> found     = findStopEvent( listEvent, current );
        int32                  index     = 0;
        if ( found.has_value() )
            index = MathUtil::clamp( static_cast<int32>( *found ) + delta, 0, lastIndex );
        else
            index = delta >= 0 ? 0 : lastIndex;
        FrameDebuggerSettings next = current;
        next._stopPass             = listEvent[static_cast<size_t>( index )]._passName;
        next._stopDraw             = listEvent[static_cast<size_t>( index )]._drawIndex;
        next._bEnabled             = SW_TRUE;
        return next;
    }

    void RenderDebugRegistrySubsystem::publishBufferList( vector<RenderBufferEntry> listEntry )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _listBuffer = std::move( listEntry );
        }
        _bufferListSerial.fetch_add( 1, std::memory_order_release );
    }

    void RenderDebugRegistrySubsystem::copyBufferList( vector<RenderBufferEntry>& outList ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outList = _listBuffer;
    }

    uint32 RenderDebugRegistrySubsystem::requestBufferRead( const string& name, uint32 slot )
    {
        scoped_lock<mutex> lock{ _mutex };
        _bufferReadRequest._name   = name;
        _bufferReadRequest._slot   = slot;
        _bufferReadRequest._serial = ++_bufferReadRequest._lastSerial;
        return _bufferReadRequest._serial;
    }

    bool RenderDebugRegistrySubsystem::takeBufferReadRequest( string& outName, uint32& outSlot, uint32& outSerial )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _bufferReadRequest._serial == 0 )
            return false;
        outName                    = std::move( _bufferReadRequest._name );
        outSlot                    = _bufferReadRequest._slot;
        outSerial                  = _bufferReadRequest._serial;
        _bufferReadRequest._serial = 0;
        _bufferReadRequest._name.clear();
        return true;
    }

    void RenderDebugRegistrySubsystem::publishBufferContent( RenderBufferContent content )
    {
        const uint32 serial = content._serial;
        {
            scoped_lock<mutex> lock{ _mutex };
            _bufferContent = std::move( content );
        }
        _bufferContentSerial.store( serial, std::memory_order_release );
    }

    bool RenderDebugRegistrySubsystem::copyBufferContent( RenderBufferContent& outContent ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _bufferContent._serial == 0 )
            return false;
        outContent = _bufferContent;
        return true;
    }

    unique_ptr<IRenderDebugHook> IRenderDebugHook::create()
    {
        // 선택 창구라 getDevRequired 가 아니다. 전용 서버 개발 구성은 Dev/Tools/Client 를 짓지 않지만 렌더러는 짓고, 서버 단위 테스트(FailedRendererKeepsRequestedPipeline)도 FrameRenderer 를 만든다.
        const Factory factory = RenderDebugRegistrySubsystemInternal::getDebugChecksTarget().get();
        return factory != nullptr ? factory() : nullptr;
    }

    Subscription IRenderDebugHook::subscribe( Factory factory )
    {
        return RegistrationUtil::bindOrLogError( RenderDebugRegistrySubsystemInternal::getDebugChecksTarget(), factory, "Render debug checks" );
    }

    SW_ENGINE_SUBSYSTEM( RenderDebugRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
