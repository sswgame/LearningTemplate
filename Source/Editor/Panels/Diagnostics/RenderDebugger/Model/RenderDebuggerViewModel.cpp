#include "pch.h"

#include "Editor/Panels/Diagnostics/RenderDebugger/Model/RenderDebuggerViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Client/Render/MaterialChangeHistorySubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimingRow.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct RenderDebuggerViewModelInternal
        {
            /** @brief 프로파일러 카운터 @p key 의 마지막 프레임 값입니다. 프로파일러가 없으면 0 입니다. */
            static uint64 getCounter( FrameProfilerSubsystem* pProfiler, ProfileKey key )
            {
                return pProfiler != nullptr ? pProfiler->getLastFrameCount( pProfiler->registerScope( key.c_str() ) ) : 0u;
            }
        };
    } // namespace

    RenderDebuggerSources RenderDebuggerViewModel::findEditorSources()
    {
        RenderDebuggerSources sources{};
        sources._pRegistry                                 = editor::findSubsystem<RenderDebugRegistrySubsystem>();
        sources._pProfiler                                 = editor::findSubsystem<FrameProfilerSubsystem>();
        sources._pMaterialChange                           = editor::findSubsystem<MaterialChangeHistorySubsystem>();
        const FrameRendererSubsystem* const pFrameRenderer = editor::findSubsystem<FrameRendererSubsystem>();
        sources._pOcclusion                                = pFrameRenderer != nullptr ? pFrameRenderer->getFrameRenderer().getOcclusionSnapshot() : nullptr;
        if ( pFrameRenderer != nullptr )
        {
            // 창이 그려지는 동안만 컬링이 빠진 수를 나눠 센다(원자 연산 비용).
            pFrameRenderer->getFrameRenderer().requestCullReasons();
            sources._cull = pFrameRenderer->getFrameRenderer().getCullStats();
            pFrameRenderer->getFrameRenderer().copyViewCullStats( sources._listCullView );
        }
        return sources;
    }

    const RenderDebuggerState& RenderDebuggerViewModel::gather( const RenderDebuggerSources& sources )
    {
        _sources = sources;
        syncRegistry();

        // 가림 사본은 렌더러가 몇 프레임마다 바꾼다 — 번호가 바뀐 것만 다시 센다.
        if ( _sources._pOcclusion != _state._pOcclusion )
        {
            _state._pOcclusion = _sources._pOcclusion;
            _state._occlusion  = _state._pOcclusion != nullptr ? OcclusionTileStats::make( *_state._pOcclusion ) : OcclusionTileStats{};
        }
        _state._cull                            = _sources._cull;
        _state._listCullView                    = _sources._listCullView;
        using Internal                          = RenderDebuggerViewModelInternal;
        FrameProfilerSubsystem* const pProfiler = _sources._pProfiler;
        _state._streaming._textureCount         = Internal::getCounter( pProfiler, ProfileKey::kTextureStreamingTextures );
        _state._streaming._belowWantedCount     = Internal::getCounter( pProfiler, ProfileKey::kTextureStreamingBelowWanted );
        _state._streaming._missingMipCount      = Internal::getCounter( pProfiler, ProfileKey::kTextureStreamingMissingMips );
        _state._streaming._uploadsWaiting       = Internal::getCounter( pProfiler, ProfileKey::kTextureUploadWaiting );
        _state._streaming._residentBytes        = Internal::getCounter( pProfiler, ProfileKey::kTextureStreamingResidentBytes );
        _state._streaming._poolBytes            = Internal::getCounter( pProfiler, ProfileKey::kTextureStreamingPoolBytes );
        _state._streaming._bytesInFlight        = Internal::getCounter( pProfiler, ProfileKey::kTextureStreamingBytesInFlight );
        if ( _state._tab == RenderDebuggerTab::VisibleScene && _sources._pRegistry != nullptr )
        {
            _sources._pRegistry->requestStats(); // 이 탭을 보는 동안만 렌더러가 센다
            _state._stats = _sources._pRegistry->getStats();
        }
        if ( _sources._pMaterialChange != nullptr )
            syncMaterialChanges();
        return _state;
    }

    void RenderDebuggerViewModel::syncMaterialChanges()
    {
        MaterialChangeHistorySubsystem& history = *_sources._pMaterialChange;
        _state._bMaterialRecording              = history.isRecording() ? SW_TRUE : SW_FALSE;
        // 호출 줄은 심볼 변환이라 느리다 — 이 탭을 보고 있고 기록이 바뀐 프레임에만 푼다.
        const uint64 serial = history.getSerial();
        if ( _state._tab != RenderDebuggerTab::MaterialChanges || serial == _materialChangeSerial )
            return;
        _materialChangeSerial = serial;
        vector<MaterialChangeRecord> listRecord;
        history.copyRecords( listRecord );
        _state._listMaterialChange.clear();
        _state._listMaterialChange.reserve( listRecord.size() );
        for ( MaterialChangeRecord& record : listRecord )
        {
            RenderMaterialChangeRow row{};
            row._target = std::move( record._ownerName );
            if ( record._name.empty() == false )
                row._target.append( "  " ).append( record._name.c_str() );
            row._previous  = std::move( record._previous );
            row._current   = std::move( record._current );
            row._caller    = history.findCaller( record._stack );
            row._pKindName = getEnumName( record._kind );
            row._count     = record._count;
            _state._listMaterialChange.push_back( std::move( row ) );
        }
    }

    void RenderDebuggerViewModel::setMaterialRecording( bool bRecording )
    {
        if ( _sources._pMaterialChange == nullptr )
            return;
        _sources._pMaterialChange->setRecording( bRecording );
        _state._bMaterialRecording = bRecording ? SW_TRUE : SW_FALSE;
    }

    // 기록기(가리키는 대상)를 비우는 명령이다 — 멤버는 안 바뀌어도 const 로 두면 읽기만 하는 쪽(`const RenderDebuggerViewModel&`)이 기록을 지울 수 있게 된다.
    // NOLINTNEXTLINE(readability-make-member-function-const)
    void RenderDebuggerViewModel::clearMaterialChanges()
    {
        if ( _sources._pMaterialChange != nullptr )
            _sources._pMaterialChange->clear();
    }

    void RenderDebuggerViewModel::syncRegistry()
    {
        RenderDebugRegistrySubsystem* const pRegistry = _sources._pRegistry;
        if ( pRegistry == nullptr )
            return;
        _state._frameDebugger = pRegistry->getFrameDebugger();
        if ( pRegistry->getDrawEventSerial() != _eventSerial )
        {
            _eventSerial = pRegistry->getDrawEventSerial();
            pRegistry->copyDrawEvents( _state._listEvent );
        }
        _state._stopEvent = _state._frameDebugger._bEnabled != SW_FALSE ? RenderDebugRegistrySubsystem::findStopEvent( _state._listEvent, _state._frameDebugger ) : nullopt;

        if ( pRegistry->getGraphSerial() != _graphSerial )
        {
            _graphSerial = pRegistry->getGraphSerial();
            pRegistry->copyGraphs( _state._listGraph );
            if ( _state._graphIndex >= _state._listGraph.size() )
                _state._graphIndex = 0;
            rebuildGraphLayout();
        }
        if ( pRegistry->getBufferListSerial() != _bufferListSerial )
        {
            _bufferListSerial = pRegistry->getBufferListSerial();
            // 고른 것은 번호가 아니라 (이름, 슬롯)으로 따라간다 — 목록 순서가 바뀌면 같은 번호가 다른 버퍼를 가리킨다.
            const bool   bSelected    = _state._selectedBuffer.has_value() && *_state._selectedBuffer < _state._listBuffer.size();
            const string selectedName = bSelected ? _state._listBuffer[*_state._selectedBuffer]._name : string{};
            const uint32 selectedSlot = bSelected ? _state._listBuffer[*_state._selectedBuffer]._slot : 0;
            pRegistry->copyBufferList( _state._listBuffer );
            _state._selectedBuffer = nullopt;
            for ( uint32 bufferIndex = 0; bSelected && bufferIndex < _state._listBuffer.size(); ++bufferIndex )
            {
                const RenderBufferEntry& entry = _state._listBuffer[bufferIndex];
                if ( entry._name == selectedName && entry._slot == selectedSlot )
                {
                    _state._selectedBuffer = bufferIndex;
                    break;
                }
            }
            // 읽은 뒤에 원소 배치가 도착할 수 있다.
            _state._bufferLayout = BufferViewLayout::make( _state._bufferContent._entry._elementSize, _scalar, findSelectedMembers() );
        }
        // 기다리던 읽기가 도착했으면 받는다(다른 요청의 결과는 버린다 — 고르기를 바꾼 사이 도착).
        const bool bContentArrived = _pendingBufferSerial != 0 && pRegistry->getBufferContentSerial() == _pendingBufferSerial;
        if ( bContentArrived && pRegistry->copyBufferContent( _state._bufferContent ) )
        {
            _pendingBufferSerial = 0;
            _state._bufferLayout = BufferViewLayout::make( _state._bufferContent._entry._elementSize, _scalar, findSelectedMembers() );
        }
        _state._bBufferReading = _pendingBufferSerial != 0 ? SW_TRUE : SW_FALSE;
    }

    void RenderDebuggerViewModel::rebuildGraphLayout()
    {
        ++_state._layoutSerial;
        _state._listPassMilliseconds.clear();
        if ( _state._graphIndex >= _state._listGraph.size() )
        {
            _state._graphLayout = RenderGraphLayout{};
            return;
        }
        const RenderGraphSnapshot& graph = _state._listGraph[_state._graphIndex];
        _state._graphLayout              = RenderGraphLayout::make( graph );
        // 패스 GPU 시간(프로파일러 · gpu.timings 와 같은 구간). 재지 않은 패스(계측 꺼짐 · 슬롯 밖)는 음수로 둔다.
        FrameProfilerSubsystem* const pProfiler = _sources._pProfiler;
        for ( const RenderGraphSnapshotPass& pass : graph._listPass )
        {
            float64    milliseconds = -1.0;
            const bool bTimeFound   = pProfiler != nullptr && GPUTimingRow::findMilliseconds( *pProfiler, pass._name.c_str(), milliseconds );
            if ( bTimeFound == false || milliseconds <= 0.0 )
                milliseconds = -1.0;
            _state._listPassMilliseconds.push_back( static_cast<float32>( milliseconds ) );
        }
    }

    void RenderDebuggerViewModel::selectTab( RenderDebuggerTab tab )
    {
        _state._tab = tab;
        if ( tab == RenderDebuggerTab::RenderGraph && _bGraphRequested == SW_FALSE )
            requestGraphCapture();
        if ( tab == RenderDebuggerTab::Buffers && _bBufferListRequested == SW_FALSE )
            requestBufferList();
    }

    void RenderDebuggerViewModel::setFrameDebuggerEnabled( bool bEnabled )
    {
        if ( _sources._pRegistry == nullptr )
            return;
        FrameDebuggerSettings frameDebuggerSettings{};
        frameDebuggerSettings._bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
        _sources._pRegistry->setFrameDebugger( frameDebuggerSettings );
        _state._frameDebugger = std::move( frameDebuggerSettings );
    }

    void RenderDebuggerViewModel::hideView()
    {
        // 가려진 탭은 프레임마다 여기로 온다. 이 창이 본 설정이 켜져 있을 때만 끈다(우편함에 프레임마다 쓰지 않는다).
        if ( _state._frameDebugger._bEnabled != SW_FALSE )
            setFrameDebuggerEnabled( false );
    }

    void RenderDebuggerViewModel::stepFrameDebugger( int32 delta )
    {
        if ( _sources._pRegistry == nullptr )
            return;
        _state._frameDebugger = RenderDebugRegistrySubsystem::stepStop( _state._listEvent, _state._frameDebugger, delta );
        _sources._pRegistry->setFrameDebugger( _state._frameDebugger );
    }

    void RenderDebuggerViewModel::selectEvent( uint32 eventIndex )
    {
        if ( _sources._pRegistry == nullptr || eventIndex >= _state._listEvent.size() )
            return;
        FrameDebuggerSettings frameDebuggerSettings = _state._frameDebugger;
        frameDebuggerSettings._stopPass             = _state._listEvent[eventIndex]._passName;
        frameDebuggerSettings._stopDraw             = _state._listEvent[eventIndex]._drawIndex;
        frameDebuggerSettings._bEnabled             = SW_TRUE;
        _sources._pRegistry->setFrameDebugger( frameDebuggerSettings );
        _state._frameDebugger = std::move( frameDebuggerSettings );
    }

    void RenderDebuggerViewModel::requestGraphCapture()
    {
        if ( _sources._pRegistry == nullptr )
            return;
        _sources._pRegistry->getGraphCaptureRequest().request();
        _bGraphRequested = SW_TRUE;
    }

    void RenderDebuggerViewModel::selectGraph( uint32 graphIndex )
    {
        if ( graphIndex >= _state._listGraph.size() || graphIndex == _state._graphIndex )
            return;
        _state._graphIndex = graphIndex;
        rebuildGraphLayout();
    }

    void RenderDebuggerViewModel::requestBufferList()
    {
        if ( _sources._pRegistry == nullptr )
            return;
        _sources._pRegistry->getBufferListRequest().request();
        _bBufferListRequested = SW_TRUE;
    }

    void RenderDebuggerViewModel::selectBuffer( uint32 bufferIndex )
    {
        if ( bufferIndex >= _state._listBuffer.size() )
            return;
        _state._selectedBuffer = bufferIndex;
        refreshBuffer();
    }

    void RenderDebuggerViewModel::refreshBuffer()
    {
        if ( _sources._pRegistry == nullptr || _state._selectedBuffer.has_value() == false )
            return;
        const RenderBufferEntry& entry = _state._listBuffer[*_state._selectedBuffer];
        _pendingBufferSerial           = _sources._pRegistry->requestBufferRead( entry._name, entry._slot );
        _state._bBufferReading         = SW_TRUE;
    }

    vector<RenderBufferEntry::Member> RenderDebuggerViewModel::findSelectedMembers() const
    {
        // 원소 배치는 목록 항목에 있다 — 읽기 결과는 바이트만 싣고, 배치는 기록이 켜진 동안의 디스패치로 목록에 찬다.
        for ( const RenderBufferEntry& entry : _state._listBuffer )
        {
            if ( entry._name == _state._bufferContent._entry._name && entry._slot == _state._bufferContent._entry._slot )
                return entry._listMember;
        }
        return {};
    }

    void RenderDebuggerViewModel::setBufferScalar( BufferViewScalar scalar )
    {
        _scalar              = scalar;
        _state._bufferLayout = BufferViewLayout::make( _state._bufferContent._entry._elementSize, scalar, findSelectedMembers() );
    }

    RenderGraphLayout RenderGraphLayout::make( const RenderGraphSnapshot& snapshot )
    {
        RenderGraphLayout layout{};
        vector<uint32>    listRowInColumn( snapshot._levelCount, 0u );
        layout._listNode.reserve( snapshot._listPass.size() );
        for ( uint32 passIndex = 0; passIndex < static_cast<uint32>( snapshot._listPass.size() ); ++passIndex )
        {
            const uint32 column = snapshot._listPass[passIndex]._level;
            if ( column >= listRowInColumn.size() )
                listRowInColumn.resize( column + 1, 0u );
            RenderGraphLayoutNode node{};
            node._pass     = passIndex;
            node._column   = column;
            node._row      = listRowInColumn[column]++;
            node._position = float2{ static_cast<float32>( column ) * kColumnSpacing, static_cast<float32>( node._row ) * kRowSpacing };
            layout._listNode.push_back( node );
        }
        layout._columnCount = static_cast<uint32>( listRowInColumn.size() );

        // 자원마다 마지막으로 쓴 패스 — 읽기(쓰기 아닌 접근)는 그 패스에서 잇는다. 한 패스 안에서는 읽기를 먼저 본다(읽고 쓰는 UAV 가 자기 자신을 잇지 않게).
        vector<optional<uint32>> listLastWriter( snapshot._listResource.size() );
        unordered_set<uint64>    uniqueLinked;
        for ( uint32 passIndex = 0; passIndex < static_cast<uint32>( snapshot._listPass.size() ); ++passIndex )
        {
            const RenderGraphSnapshotPass& pass = snapshot._listPass[passIndex];
            for ( const RenderGraphSnapshotAccess& access : pass._listAccess )
            {
                const bool bRead        = isRenderGraphWriteAccess( access._access ) == false || access._access == RenderGraphAccess::UnorderedAccess;
                const bool bWriterKnown = access._resource < listLastWriter.size() && listLastWriter[access._resource].has_value();
                if ( bRead == false || bWriterKnown == false )
                    continue;
                const uint32 fromPass = *listLastWriter[access._resource];
                if ( fromPass == passIndex )
                    continue;
                // 같은 (앞 패스, 뒤 패스) 쌍은 첫 자원 하나로 한 줄이다 — 이어진 줄을 훑으면 줄 수의 제곱이다.
                const uint64 linkKey = ( static_cast<uint64>( fromPass ) << 32u ) | passIndex;
                if ( uniqueLinked.insert( linkKey ).second )
                    layout._listLink.push_back( RenderGraphLayoutLink{ fromPass, passIndex, access._resource } );
            }
            for ( const RenderGraphSnapshotAccess& access : pass._listAccess )
            {
                if ( isRenderGraphWriteAccess( access._access ) && access._resource < listLastWriter.size() )
                    listLastWriter[access._resource] = passIndex;
            }
        }
        return layout;
    }

    BufferViewLayout BufferViewLayout::make( uint32 elementSize, BufferViewScalar scalar, const vector<RenderBufferEntry::Member>& listMember )
    {
        BufferViewLayout layout{};
        layout._stride      = elementSize;
        layout._columnCount = MathUtil::min( elementSize / kCellBytes, kMaxColumnCount );
        layout._scalar      = scalar;
        for ( uint32 column = 0; column < layout._columnCount; ++column )
        {
            const uint32                     offset  = column * kCellBytes;
            const RenderBufferEntry::Member* pMember = nullptr;
            for ( const RenderBufferEntry::Member& member : listMember )
            {
                if ( member._offset <= offset && offset < member._offset + member._sizeBytes )
                    pMember = &member;
            }
            StringBuilder<constant::buffer::kMax64> name;
            BufferViewScalar                        columnScalar = BufferViewScalar::Hex;
            if ( pMember == nullptr )
            {
                name.appendFormat( "+%#", offset );
            }
            else
            {
                name.append( pMember->_name );
                if ( pMember->_sizeBytes > kCellBytes )
                    name.appendFormat( "[%#]", ( offset - pMember->_offset ) / kCellBytes );
                columnScalar = toViewScalar( pMember->_scalar );
            }
            layout._listColumnName.emplace_back( name.view() );
            layout._listColumnScalar.push_back( columnScalar );
        }
        return layout;
    }

    BufferViewScalar BufferViewLayout::toViewScalar( ShaderScalarKind scalar )
    {
        switch ( scalar )
        {
            case ShaderScalarKind::Float:
            {
                return BufferViewScalar::Float;
            }
            case ShaderScalarKind::Int:
            {
                return BufferViewScalar::Int;
            }
            case ShaderScalarKind::Uint:
            case ShaderScalarKind::Bool:
            {
                return BufferViewScalar::Uint;
            }
            case ShaderScalarKind::Unknown:
            case ShaderScalarKind::Count:
            {
                break;
            }
        }
        return BufferViewScalar::Hex;
    }

    uint32 BufferViewLayout::getRowCount( size_t byteCount ) const
    {
        if ( _stride == 0 )
            return 0;
        return static_cast<uint32>( MathUtil::min( byteCount / _stride, static_cast<size_t>( kMaxRowCount ) ) );
    }

    bool BufferViewLayout::formatRow( const vector<uint8>& byte, uint32 row, vector<string>& outListCell ) const
    {
        outListCell.clear();
        const size_t rowOffset = static_cast<size_t>( row ) * _stride;
        if ( _stride == 0 || rowOffset + _stride > byte.size() )
            return false;
        for ( uint32 column = 0; column < _columnCount; ++column )
        {
            uint32 bits = 0;
            Memory::copy( &bits, byte.data() + rowOffset + static_cast<size_t>( column ) * kCellBytes, kCellBytes );
            StringBuilder<constant::buffer::kMax32> cell;
            switch ( _scalar == BufferViewScalar::Shader ? _listColumnScalar[column] : _scalar )
            {
                case BufferViewScalar::Float:
                {
                    cell.appendFormat( "%.6g", static_cast<float64>( BitUtil::bitsToFloat( bits ) ) );
                    break;
                }
                case BufferViewScalar::Int:
                {
                    int32 value = 0;
                    Memory::copy( &value, &bits, sizeof( value ) );
                    cell.appendFormat( "%#", value );
                    break;
                }
                case BufferViewScalar::Hex:
                {
                    cell.appendFormat( "0x%08X", bits );
                    break;
                }
                case BufferViewScalar::Uint:
                case BufferViewScalar::Shader:
                case BufferViewScalar::Count:
                {
                    cell.appendFormat( "%#", bits );
                    break;
                }
            }
            outListCell.emplace_back( cell.view() );
        }
        return true;
    }

    const utf8* BufferViewLayout::getScalarLabel( BufferViewScalar scalar )
    {
        switch ( scalar )
        {
            case BufferViewScalar::Shader:
                return "shader";
            case BufferViewScalar::Float:
                return "float";
            case BufferViewScalar::Uint:
                return "uint";
            case BufferViewScalar::Int:
                return "int";
            case BufferViewScalar::Hex:
                return "hex";
            case BufferViewScalar::Count:
                break;
        }
        return "";
    }
} // namespace sw::editor
