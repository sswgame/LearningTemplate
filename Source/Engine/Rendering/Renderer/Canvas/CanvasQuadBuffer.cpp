#include "pch.h"

#include "Engine/Rendering/Renderer/Canvas/CanvasQuadBuffer.h"

#include "Core/Hash/RandomMix.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"

namespace sw
{
    CanvasQuadBuffer::CanvasQuadBuffer()
        : _listAnchorScratch{}
        , _listUploadedAnchor{}
        , _listUploadedSegment{}
        , _listTargetQuadBase{}
        , _quadBuffer{}
        , _mainQuadBase{ 0 }
        , _devOverlayQuadBase{ 0 }
    {
    }

    CanvasQuadBuffer::~CanvasQuadBuffer() = default;

    void CanvasQuadBuffer::upload( const RHIUploadPhase& phase, const CanvasFrameData& frame, bool bNeedsUAV )
    {
        IRHIDevice& device = phase.getDevice();
        // 앞에 화면 앵커, 그 뒤에 주 출력, 그 뒤에 개발 겹치기, 그 뒤에 대상들을 잇는다. 목록(구간)마다 내용 번호 · 자리 · 수가 지난번과 같고 버퍼가 그대로면 올리지 않는다
        // (번호 0 은 "모른다" 라 늘 올린다). 앵커는 바뀐 것만 올린다.
        const uint32 anchorCount = static_cast<uint32>( frame._listAnchor.size() );
        _mainQuadBase            = anchorCount;
        _devOverlayQuadBase      = anchorCount + static_cast<uint32>( frame.getMainOutput()._listQuad.size() );
        uint32 quadCount         = _devOverlayQuadBase + static_cast<uint32>( frame.getDevOverlay()._listQuad.size() );
        _listTargetQuadBase.clear();
        for ( const CanvasTargetDrawList& target : frame._listTarget )
        {
            _listTargetQuadBase.push_back( quadCount );
            quadCount += static_cast<uint32>( target._pList->_listQuad.size() );
        }
        if ( quadCount == 0 )
            return;
        // 마커 투영 컴퓨트가 앵커 원소를 쓰려면 이 버퍼에 UAV 가 있어야 한다. 마커가 처음 올라온 프레임에 UAV 없이 만들어진 버퍼는 다시 만들고 내용을 다시 올린다.
        const uint64 previousGeneration = _quadBuffer._generation;
        const bool   bBufferWithoutUAV  = _quadBuffer.isValid() && _quadBuffer._uav == kInvalidDescriptorIndex;
        if ( bNeedsUAV && bBufferWithoutUAV )
            _quadBuffer.release( &device );
        const RHIBufferUsage quadUsage = bNeedsUAV ? kRHIStructuredReadWriteUsage : RHIBufferUsage::ShaderResource;
        // 모자라면 `ensureCapacity` 가 1.5 배로 키워 다시 만든다(프레임마다 조금씩 늘 때 다시 만들기를 줄인다).
        if ( _quadBuffer.ensureCapacity( &device, sizeof( CanvasQuad ), quadCount, quadUsage, true, bNeedsUAV, nullptr ) == false )
        {
            SW_LOG_ERROR_ID( "Canvas.FailedCreateCanvasQuad", "Failed to create the canvas quad buffer (%# quads) - the canvas is not drawn", quadCount );
            _listUploadedSegment.clear();
            return;
        }
        const bool bNewBuffer = _quadBuffer._generation != previousGeneration;
        if ( bNewBuffer )
            _listUploadedSegment.clear();

        const size_t targetCount = frame._listTarget.size();
        _listUploadedSegment.resize( 2 + targetCount );
        uploadSegment( phase, 0, frame.getMainOutput()._listQuad, _mainQuadBase, makeSignature( frame._contentRevision, 0 ) );
        uploadSegment( phase, 1, frame.getDevOverlay()._listQuad, _devOverlayQuadBase, makeSignature( frame._devOverlayRevision, 0 ) );
        for ( size_t index = 0; index < targetCount; ++index )
        {
            const CanvasTargetDrawList& target = frame._listTarget[index];
            uploadSegment( phase, 2 + index, target._pList->_listQuad, _listTargetQuadBase[index], makeSignature( target._contentRevision, target._targetPath.getHash() ) );
        }
        uploadAnchors( phase, frame._listAnchor, bNewBuffer );
    }

    uint64 CanvasQuadBuffer::makeSignature( uint64 revision, uint64 salt )
    {
        if ( revision == 0 )
            return 0;
        const uint64 signature = RandomMix::mix64( ( revision * RandomMix::kGoldenRatio64 ) ^ salt );
        return signature == 0 ? 1 : signature;
    }

    void CanvasQuadBuffer::uploadSegment( const RHIUploadPhase& phase, size_t index, const vector<CanvasQuad>& listQuad, uint32 offset, uint64 signature )
    {
        UploadedSegment& segment = _listUploadedSegment[index];
        const uint32     count   = static_cast<uint32>( listQuad.size() );
        const bool       bSame   = signature != 0 && segment._signature == signature && segment._offset == offset && segment._count == count;
        if ( bSame )
            return;
        const uint32 stride    = static_cast<uint32>( sizeof( CanvasQuad ) );
        const bool   bUploaded = _quadBuffer.upload( phase, listQuad.data(), count * stride, offset * stride ) == RHISubmitResult::Accepted;
        segment                = UploadedSegment{ bUploaded ? signature : 0, offset, count }; // 못 올렸으면 다음 프레임이 다시 낸다
    }

    void CanvasQuadBuffer::uploadAnchors( const RHIUploadPhase& phase, const vector<CanvasAnchor>& listAnchor, bool bForce )
    {
        const bool bSameAnchors = bForce == false && listAnchor.size() == _listUploadedAnchor.size() &&
                                  ( listAnchor.empty() || Memory::compare( listAnchor.data(), _listUploadedAnchor.data(), listAnchor.size() * sizeof( CanvasAnchor ) ) == 0 );
        if ( bSameAnchors )
            return; // 같은 내용이라 사본을 다시 만들지 않는다(프레임마다 오던 대입)
        if ( listAnchor.empty() )
        {
            _listUploadedAnchor.clear();
            return;
        }
        // 앵커 하나가 사각형 원소 하나다(셰이더는 그 rect 만 읽는다). 구조 버퍼 하나에 두어 캔버스 패스의 바인딩을 늘리지 않는다.
        _listAnchorScratch.resize( listAnchor.size() );
        for ( size_t index = 0; index < listAnchor.size(); ++index )
        {
            const CanvasAnchor& anchor      = listAnchor[index];
            _listAnchorScratch[index]._rect = float4{ anchor._position._x, anchor._position._y, anchor._scale, 0.0f };
        }
        if ( _quadBuffer.upload( phase, _listAnchorScratch.data(), static_cast<uint32>( listAnchor.size() * sizeof( CanvasQuad ) ) ) == RHISubmitResult::Accepted )
            _listUploadedAnchor = listAnchor;
        else
            _listUploadedAnchor.clear(); // 다음 프레임이 다시 낸다
    }

    void CanvasQuadBuffer::release( IRHIDevice* pDevice )
    {
        _quadBuffer.release( pDevice );
        _listUploadedSegment.clear();
        _listUploadedAnchor.clear();
    }
} // namespace sw
