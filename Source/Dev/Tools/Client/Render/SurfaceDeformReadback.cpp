#include "pch.h"

#include "Dev/Tools/Client/Render/SurfaceDeformReadback.h"

#include "Core/Base/AsyncLoadState.h"
#include "Core/Concurrency/scoped_lock.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSurfaceDeformReadbackField{};
        template <>
        constexpr PrivateField<&SurfaceDeformLayer::_next> kSurfaceDeformReadbackField<struct NextFrame>{};
        template <>
        constexpr PrivateField<&SurfaceDeformLayer::_frame> kSurfaceDeformReadbackField<struct DrawnFrame>{};
    } // namespace

    shared_ptr<const SurfaceDeformSnapshot> SurfaceDeformSnapshotRequest::findOrRequest( const shared_ptr<SurfaceDeformLayer>& pLayer )
    {
        const uint64       published = kSurfaceDeformReadbackField<NextFrame>.read( *pLayer )._serial;
        scoped_lock<mutex> lock{ _mutex };
        const bool         bSameLayer = _layer.lock() == pLayer;
        const bool         bFresh     = _pSnapshot != nullptr && ( _answeredSerial == 0 || _answeredSerial == published );
        if ( bSameLayer && bFresh )
        {
            _answeredSerial = published;
            return _pSnapshot;
        }
        if ( bSameLayer == false || _pSnapshot != nullptr )
        {
            _layer          = pLayer;
            _pSnapshot      = nullptr;
            _minimumSerial  = published + 1; // 이미 넣었으나 게시하지 않은 자국은 다음 프레임의 것이다
            _answeredSerial = 0;
        }
        return nullptr;
    }

    shared_ptr<SurfaceDeformLayer> SurfaceDeformSnapshotRequest::findPending( uint64& outMinimumSerial ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outMinimumSerial = _minimumSerial;
        return _pSnapshot == nullptr ? _layer.lock() : nullptr;
    }

    void SurfaceDeformSnapshotRequest::publish( const weak_ptr<SurfaceDeformLayer>& layer, SurfaceDeformSnapshot&& snapshot )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _layer.lock() == layer.lock() && snapshot._frameSerial >= _minimumSerial )
            _pSnapshot = make_shared<SurfaceDeformSnapshot>( std::move( snapshot ) );
    }

    void SurfaceDeformReadback::update( IRHIDevice& device, SurfaceDeformSnapshotRequest& request )
    {
        if ( _read.isSubmitted() )
        {
            const AsyncLoadState state = _read.poll( _snapshot._listByte );
            if ( state == AsyncLoadState::Pending )
                return;
            if ( state == AsyncLoadState::Ready )
            {
                _snapshot._layout = _read.getLayout();
                request.publish( _layer, std::move( _snapshot ) );
            }
            _snapshot = SurfaceDeformSnapshot{};
            return; // 실패한 읽기는 요청이 남아 다음 프레임에 다시 낸다
        }
        uint64                               minimumSerial = 0;
        const shared_ptr<SurfaceDeformLayer> pLayer        = request.findPending( minimumSerial );
        const RHITextureSlot* const          pTexture      = pLayer != nullptr ? pLayer->findLayerTexture() : nullptr;
        if ( pTexture == nullptr )
            return;
        const uint64 drawnSerial = kSurfaceDeformReadbackField<DrawnFrame>.read( *pLayer )._serial;
        // 정한 것이 남았으면 PSO 가 아직이라 텍스처가 앞 프레임의 것이다.
        const bool bBehind = drawnSerial < minimumSerial || ReflectedFieldRead::read<bool>( *pLayer, "_bPlanned" );
        if ( bBehind || _read.submit( device, pTexture->_texture, 0 ) != RHISubmitResult::Accepted )
            return;
        _snapshot._params      = pLayer->makeShaderParams();
        _snapshot._frameSerial = drawnSerial;
        _layer                 = pLayer;
    }

    void SurfaceDeformReadback::release()
    {
        _read.discard();
        _layer.reset();
    }
} // namespace sw
