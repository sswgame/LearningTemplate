#include "pch.h"

#include "Engine/World/TileMap/Shadow/ShadowCaster2DComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/TileMap/TileMapComponent.h"

namespace sw
{
    void ShadowCaster2DComponent::appendGPUShadowSegments( vector<GPULight>& inoutListLight ) const
    {
        const GameObject* pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        const auto appendRecord = [&inoutListLight]( const float4& segment, const float2& outward )
        {
            GPULight record{};
            record._positionRadius = segment;
            record._colorIntensity = float4{ outward._x, outward._y, 0.0f, 0.0f };
            record._directionType  = float4{ 0.0f, 0.0f, 0.0f, static_cast<float32>( shaderslot::kLightTypeShadow2D ) };
            inoutListLight.push_back( record );
        };
        if ( _bUseTileMap )
        {
            const TileMapComponent* pTiles = pOwner->getComponent<TileMapComponent>();
            if ( pTiles != nullptr )
            {
                vector<float4> listSegment;
                vector<float2> listOutward;
                pTiles->computeWorldOutline( listSegment, listOutward );
                for ( size_t segmentIndex = 0; segmentIndex < listSegment.size(); ++segmentIndex )
                {
                    appendRecord( listSegment[segmentIndex], listOutward[segmentIndex] );
                }
                return;
            }
        }
        // 상자: 네 모서리를 월드로 옮기고, 변마다 바깥쪽은 가운데에서 멀어지는 쪽이다(거울 변환이어도 맞다).
        const float4x4 world        = getWorldMatrix();
        const float32  halfX        = _size._x * 0.5f;
        const float32  halfY        = _size._y * 0.5f;
        const float3   arrCorner[4] = { float3::transform( float3{ -halfX, -halfY, 0.0f }, world ), float3::transform( float3{ halfX, -halfY, 0.0f }, world ),
                                        float3::transform( float3{ halfX, halfY, 0.0f }, world ), float3::transform( float3{ -halfX, halfY, 0.0f }, world ) };
        const float3   center       = float3::transform( float3{ 0.0f, 0.0f, 0.0f }, world );
        for ( uint32 edgeIndex = 0; edgeIndex < 4; ++edgeIndex )
        {
            const float3& start = arrCorner[edgeIndex];
            const float3& end   = arrCorner[( edgeIndex + 1 ) % 4];
            float2        normal{ end._y - start._y, start._x - end._x };
            const float2  middle{ ( start._x + end._x ) * 0.5f - center._x, ( start._y + end._y ) * 0.5f - center._y };
            if ( normal._x * middle._x + normal._y * middle._y < 0.0f )
                normal = float2{ -normal._x, -normal._y };
            if ( normal.getLengthSquared() > MathUtil::kEpsilon )
                normal = normal.normalize();
            appendRecord( float4{ start._x, start._y, end._x, end._y }, normal );
        }
    }
} // namespace sw
