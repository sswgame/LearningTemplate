#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/RealtimeReflectionCapture.h"

#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/IRenderTargetDeclarationSink.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewCapture.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Visual/Component/ReflectionProbeComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    RealtimeReflectionCapture::RealtimeReflectionCapture()
        : _filterJob{ "RealtimeReflectionFilter", &RealtimeReflectionCapture::filterFaces }
        , _faceSet{}
        , _cycleOrigin{}
        , _probeID{ 0 }
        , _serial{ 1 }
        , _faceIndex{ ReflectionProbeAsset::kFaceCount }
        , _updateCount{ 0 }
    {
    }

    RealtimeReflectionCapture::~RealtimeReflectionCapture() = default;

    void RealtimeReflectionCapture::filterFaces( const FilterInput& input, FilterOutput& outOutput )
    {
        const expected<void> made = input._faceSet.makeProbeData( outOutput._data, ReflectionFilterMode::GPU );
        outOutput._error          = made.has_value() ? string{} : StringUtil::toString( made.error() );
        input._pFinished->store( true );
    }

    bool RealtimeReflectionCapture::update( GameObjectManager& manager, FrameViewCaptureMailbox& mailbox, uint32 mipCount, RenderViewRequest& outRequest )
    {
        applyFilteredFaces( manager );
        const bool bFilterPending = _filterJob.getFrameJob()->isPending();
        if ( bFilterPending == false )
        {
            const double3& origin       = manager.getWorldOrigin()._position;
            const bool     bCycleBroken = findCurrentProbe( manager ) == nullptr || _cycleOrigin != origin;
            if ( bCycleBroken || _faceIndex == ReflectionProbeAsset::kFaceCount )
            {
                const ReflectionProbeComponent* const pNext = findNextProbe( manager );
                if ( pNext == nullptr )
                {
                    _probeID   = 0;
                    _faceIndex = ReflectionProbeAsset::kFaceCount;
                    return false;
                }
                _probeID     = pNext->getComponentID();
                _faceSet     = pNext->makeFaceSet( mipCount );
                _cycleOrigin = origin;
                _faceIndex   = 0;
                ++_serial; // 앞 바퀴가 부탁한 그림이 뒤늦게 와도 이 바퀴의 면으로 받지 않는다
            }
            FrameViewCaptureResult result;
            if ( mailbox.take( _serial, result ) )
                storeFace( std::move( result ) );
        }
        fillRequest( outRequest );
        const bool bWaiting = _filterJob.getFrameJob()->isPending() || mailbox.getDrawnSerial() == _serial;
        outRequest._bRender = bWaiting ? SW_FALSE : SW_TRUE;
        return true;
    }

    void RealtimeReflectionCapture::applyFilteredFaces( GameObjectManager& manager )
    {
        const bool bFinished = _filterJob.getFrameJob()->isPending() && _filterJob.getInput()._pFinished->load();
        if ( bFinished == false )
            return;
        const FilterOutput* const pOutput = _filterJob.finish();
        ReflectionProbeComponent* pProbe  = findCurrentProbe( manager );
        if ( pOutput == nullptr || pProbe == nullptr )
            return; // 접는 사이 프로브가 사라졌거나 실시간을 껐다
        if ( pOutput->_error.empty() == false )
        {
            SW_LOG_ERROR_ONCE_FOR_ID( "RealtimeReflectionCapture.FilterFailed", pOutput->_error, "실시간 반사 프로브의 면을 접지 못했습니다(%#)", pOutput->_error.c_str() );
            return;
        }
        ReflectionProbeAsset data = pOutput->_data;
        data._capturePosition     = WorldOrigin{ _cycleOrigin }.toAbsolute( data._capturePosition ); // 에셋의 찍은 자리는 절대 자리다
        if ( pProbe->applyRealtimeProbeData( std::move( data ) ) )
            ++_updateCount;
    }

    void RealtimeReflectionCapture::storeFace( FrameViewCaptureResult&& result )
    {
        // 렌더 타깃은 먼저 만든 쪽이 크기를 정하므로 받은 크기를 그대로 쓴다. 면은 정사각이어야 접힌다.
        ReflectionProbeFaceSet::Capture& face = _faceSet._arrFace[_faceIndex];
        face._bytes                           = std::move( result._bytes );
        face._rowBytes                        = result._rowBytes;
        face._size                            = MathUtil::min( result._width, result._height );
        ++_faceIndex;
        ++_serial;
        if ( _faceIndex < ReflectionProbeAsset::kFaceCount )
            return;
        // 여러 프레임에 걸쳐 돌고 끝났을 때만 거둔다. Low 줄이라 프레임 안의 합류가 집지 않는다.
        _filterJob.launchBackground( [this]( FilterInput& input, FilterOutput& )
        {
            input._faceSet   = std::move( _faceSet ); // 면 여섯의 바이트만 넘어간다 - 카메라 · 크기는 값이라 남고 `fillRequest` 가 계속 읽는다
            input._pFinished = make_shared<atomic<bool>>( false );
            return true;
        } );
    }

    ReflectionProbeComponent* RealtimeReflectionCapture::findCurrentProbe( const GameObjectManager& manager ) const
    {
        for ( ReflectionProbeComponent* pProbe : manager.getComponentRegistry().getAll<ReflectionProbeComponent>() )
        {
            const bool bCurrent = pProbe != nullptr && pProbe->getComponentID() == _probeID;
            if ( bCurrent )
                return pProbe->isRealtime() && pProbe->isActiveInHierarchy() ? pProbe : nullptr;
        }
        return nullptr;
    }

    ReflectionProbeComponent* RealtimeReflectionCapture::findNextProbe( const GameObjectManager& manager ) const
    {
        ReflectionProbeComponent* pFirst = nullptr;
        ReflectionProbeComponent* pNext  = nullptr;
        for ( ReflectionProbeComponent* pProbe : manager.getComponentRegistry().getAll<ReflectionProbeComponent>() )
        {
            const bool bRealtime = pProbe != nullptr && pProbe->isRealtime() && pProbe->isActiveInHierarchy();
            if ( bRealtime == false )
                continue;
            const uint64 probeID = pProbe->getComponentID();
            if ( pFirst == nullptr || probeID < pFirst->getComponentID() )
                pFirst = pProbe;
            const bool bCloser = pNext == nullptr || probeID < pNext->getComponentID();
            if ( probeID > _probeID && bCloser )
                pNext = pProbe;
        }
        return pNext != nullptr ? pNext : pFirst;
    }

    void RealtimeReflectionCapture::fillRequest( RenderViewRequest& outRequest ) const
    {
        const uint32                           faceIndex = MathUtil::min( _faceIndex, ReflectionProbeAsset::kFaceCount - 1u );
        const ReflectionProbeFaceSet::Capture& face      = _faceSet._arrFace[faceIndex];
        // 면 크기마다 렌더 타깃이 하나다 - 크기가 다른 프로브가 같은 이름을 나눠 쓰면 먼저 만든 크기로 찍힌다.
        StringBuilder<constant::buffer::kMax64> pathBuilder;
        pathBuilder.appendFormat( "%#reflection_capture_%#", IRenderTargetDeclarationSink::kPathPrefix, _faceSet._arrFace[0]._size );

        outRequest                             = RenderViewRequest{};
        outRequest._viewProj                   = face._viewProj;
        outRequest._position                   = _faceSet._capturePosition;
        outRequest._renderTexture              = hashed_string( pathBuilder.view() );
        outRequest._outputType                 = RenderViewOutputType::RenderTexture;
        outRequest._outputWidth                = _faceSet._arrFace[0]._size;
        outRequest._outputHeight               = _faceSet._arrFace[0]._size;
        outRequest._viewID                     = kViewID;
        outRequest._captureSerial              = _serial;
        outRequest._settings._projectionScaleY = 1.0f; // 1 / tan( 90° / 2 )
        outRequest._settings._bPostProcess     = SW_FALSE;
        outRequest._settings._bCut             = SW_TRUE; // 그릴 때마다 다른 면이라 시간 누적 기록을 잇지 않는다
    }
} // namespace sw
