#include "pch.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasOverlays.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"

namespace sw
{
    SW_DEFINE_REGISTRY( CanvasOverlayRegistration::getEntries, RegistrationList<build::PresentInDev<const CanvasOverlayRegistration>>, RegistrationOrder::ByOrderThenName )

    CanvasOverlayTarget::CanvasOverlayTarget( CanvasFrameData& inoutFrame, const float2& targetSize, bool bHostRenderTarget )
        : _frame{ inoutFrame }
        , _pMainOverlay{}
        , _pDevOverlay{}
        , _targetSize{ targetSize }
        , _layer{ CanvasOverlayLayer::MainOutput }
        , _bHostRenderTarget{ static_cast<uint8>( bHostRenderTarget ? SW_TRUE : SW_FALSE ) }
        , _reservedFlags{ 0 }
    {
    }

    CanvasOverlayTarget::~CanvasOverlayTarget() = default;

    CanvasDrawList& CanvasOverlayTarget::getOrCreateDrawList()
    {
        if ( _layer == CanvasOverlayLayer::DevOverlay && _bHostRenderTarget == SW_TRUE )
            return *const_pointer_cast<CanvasDrawList>( getOrCreateDevOverlayTarget()._pList ); // 이 경로의 목록은 아래에서 만든 것뿐이라 다른 쪽이 쥐지 않는다
        const bool                  bDev     = _layer == CanvasOverlayLayer::DevOverlay;
        shared_ptr<CanvasDrawList>& pOverlay = bDev ? _pDevOverlay : _pMainOverlay;
        if ( pOverlay == nullptr )
        {
            pOverlay = make_shared<CanvasDrawList>( bDev ? _frame.getDevOverlay() : _frame.getMainOutput() );
            if ( bDev )
                _frame._pDevOverlay = pOverlay;
            else
                _frame._pMainOutput = pOverlay;
            if ( pOverlay->isEmpty() )
                pOverlay->_targetSize = _targetSize; // 실린 목록이 없는 프레임 — 가위가 맞게 대상 크기를 둔다
        }
        return *pOverlay;
    }

    void CanvasOverlayTarget::markContentChanged()
    {
        if ( _layer == CanvasOverlayLayer::MainOutput )
            _frame._contentRevision = 0;
        else if ( _bHostRenderTarget == SW_TRUE )
            getOrCreateDevOverlayTarget()._contentRevision = 0;
        else
            _frame._devOverlayRevision = 0;
    }

    CanvasTargetDrawList& CanvasOverlayTarget::getOrCreateDevOverlayTarget()
    {
        // 앞선 개발 겹치기(디버그 HUD 화면)가 이미 실었으면 그 사본에 이어 칠한다(패킷이 든 값이라 제자리에 써도 된다). 대상은 몇 개뿐이라 찾을 때마다 훑는다.
        static const hashed_string s_targetPath( CanvasFrameData::kDevOverlayTargetPath );
        CanvasTargetDrawList*      pFound = VectorUtil::findBy<&CanvasTargetDrawList::_targetPath>( _frame._listTarget, s_targetPath );
        if ( pFound != nullptr )
            return *pFound;
        CanvasTargetDrawList& target     = _frame._listTarget.emplace_back();
        target._targetPath               = s_targetPath;
        shared_ptr<CanvasDrawList> pList = make_shared<CanvasDrawList>();
        pList->_targetSize               = _targetSize;
        target._pList                    = std::move( pList );
        target._clearColor               = float4{};
        target._contentRevision          = 0;
        return target;
    }

    void CanvasOverlays::paintAll( const CanvasOverlayContext& context, CanvasOverlayTarget& target )
    {
        const RegistrationList<build::PresentInDev<const CanvasOverlayRegistration>>& registrations = CanvasOverlayRegistration::getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            const CanvasOverlayRegistration* pRegistration = registrations.getAt( index );
            target.setLayer( pRegistration->_layer );
            pRegistration->_pFunction( context, target );
        }
    }
} // namespace sw
