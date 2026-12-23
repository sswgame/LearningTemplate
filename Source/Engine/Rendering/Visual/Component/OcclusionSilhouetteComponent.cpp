#include "pch.h"

#include "Engine/Rendering/Visual/Component/OcclusionSilhouetteComponent.h"

#include "Core/Math/Color.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    OcclusionSilhouetteComponent::OcclusionSilhouetteComponent( GameObject& owner )
        : Component{ owner }
        , _bEnabled{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    void OcclusionSilhouetteComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        applyToMeshes();
    }

    void OcclusionSilhouetteComponent::onEndPlay()
    {
        // 풀에 돌아간 오브젝트가 다른 역할로 다시 나와도 실루엣이 남지 않게 지운다.
        GameObject& owner = getOwner();
        owner.forEachComponentOfType<MeshComponent>( []( MeshComponent* pMesh )
        { pMesh->setSilhouette( InstanceHighlight{} ); } );
        Component::onEndPlay();
    }

    void OcclusionSilhouetteComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        applyToMeshes();
    }

    void OcclusionSilhouetteComponent::setEnabled( bool bEnabled )
    {
        _bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
        applyToMeshes();
    }

    void OcclusionSilhouetteComponent::setMode( OcclusionSilhouetteMode mode )
    {
        _mode = mode;
        applyToMeshes();
    }

    void OcclusionSilhouetteComponent::setColor( const float4& color )
    {
        _color = color;
        applyToMeshes();
    }

    InstanceHighlight OcclusionSilhouetteComponent::makeHighlight() const
    {
        if ( _bEnabled == SW_FALSE )
            return InstanceHighlight{};
        InstanceHighlight highlight{};
        highlight._style   = _mode == OcclusionSilhouetteMode::Outline ? InstanceHighlightStyle::OccludedOutline : InstanceHighlightStyle::OccludedFill;
        highlight._color   = Color::decodeSRGB( float3{ _color._x, _color._y, _color._z } ); // 셰이더는 장면 색(선형)에 그대로 섞는다
        highlight._opacity = _color._w;
        return highlight;
    }

    void OcclusionSilhouetteComponent::applyToMeshes()
    {
        GameObject&             owner     = getOwner();
        const InstanceHighlight highlight = makeHighlight();
        owner.forEachComponentOfType<MeshComponent>( [&highlight]( MeshComponent* pMesh )
        { pMesh->setSilhouette( highlight ); } );
    }
} // namespace sw
