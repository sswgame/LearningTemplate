#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraOcclusionFader.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

namespace sw
{
    void CameraOcclusionFader::step( const CameraOcclusionDef& def, const vector<uint64>& hitObjectIDs, float32 deltaTime )
    {
        // 지난 걸음에 다 돌아온 물체는 부르는 쪽이 1 을 썼다. 이제 뺀다.
        const size_t countBefore = _occluders.size();
        VectorUtil::removeIf( _occluders, []( const CameraOccluder& occluder )
        { return occluder._bHit == 0 && occluder._opacity >= 1.0f; } );
        if ( _occluders.size() != countBefore )
            ++_setVersion;
        for ( CameraOccluder& occluder : _occluders )
        {
            occluder._bHit = 0;
        }
        if ( def._mode != CameraOcclusionMode::None )
        {
            _mode = def._mode;
            for ( const uint64 objectID : hitObjectIDs )
            {
                CameraOccluder* pFound = VectorUtil::findIf( _occluders, [objectID]( const CameraOccluder& occluder )
                { return occluder._objectID == objectID; } );
                if ( pFound == nullptr )
                {
                    _occluders.push_back( CameraOccluder{ objectID, 1.0f, 0 } );
                    pFound = &_occluders.back();
                    ++_setVersion;
                }
                pFound->_bHit = 1;
            }
        }
        // 1 과 바닥 사이 전체를 `fade` 에 간다. 시간이 0 이면 바로 끝 값이다.
        const float32 minOpacity = MathUtil::saturate( def._opacity );
        const float32 seconds    = def._fade.toSecondsFloat32();
        const float32 move       = seconds > 0.0f && minOpacity < 1.0f ? ( 1.0f - minOpacity ) * MathUtil::max( 0.0f, deltaTime ) / seconds : 1.0f;
        for ( CameraOccluder& occluder : _occluders )
        {
            const float32 target = occluder._bHit != 0 ? minOpacity : 1.0f;
            occluder._opacity    = occluder._opacity > target ? MathUtil::max( target, occluder._opacity - move ) : MathUtil::min( target, occluder._opacity + move );
        }
    }

    const CameraOccluder* CameraOcclusionFader::findOccluder( uint64 objectID ) const
    {
        return VectorUtil::findIf( _occluders, [objectID]( const CameraOccluder& occluder )
        { return occluder._objectID == objectID; } );
    }

    float32 CameraOcclusionFader::findOpacity( uint64 objectID ) const
    {
        const CameraOccluder* pFound = findOccluder( objectID );
        return pFound != nullptr ? pFound->_opacity : 1.0f;
    }

    InstanceCameraFade CameraOcclusionFader::makeFade( const CameraOccluder& occluder ) const
    {
        InstanceCameraFade fade;
        fade._mode    = occluder._opacity < 1.0f ? _mode : CameraOcclusionMode::None;
        fade._opacity = occluder._opacity;
        return fade;
    }
} // namespace sw
