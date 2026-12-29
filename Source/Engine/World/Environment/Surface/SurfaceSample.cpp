#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceSample.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct SurfaceSampleInternal
        {
            /**
             * @brief 맞은 바디가 지형이면 그 점의 가장 무거운 레이어가 적은 재질과 그 레이어의 늘 젖음을 @p inoutSample 에 씁니다. 지형이 아니거나 레이어가 재질을 적지 않았으면 그대로 둡니다.
             * @details 가장 무거운 레이어 하나다(언리얼 Landscape Physical Material Output · 유니티 Terrain 의 가장 큰 알파맵 레이어와 같다) — 섞인 경계는 무게가 큰 쪽이 이긴다.
             */
            static void applyTerrainLayer( const GameObjectManager& manager, const CharacterHitResult& hit, SurfaceSample& inoutSample )
            {
                const TerrainComponent* pTerrain    = TerrainComponent::findTerrainAt( manager, hit._point._x, hit._point._z );
                const bool              bHitTerrain = pTerrain != nullptr && hit._pObject != nullptr && &pTerrain->getOwner() == hit._pObject;
                if ( bHitTerrain == false )
                    return;
                const SurfaceLayerWeights weights   = pTerrain->computeLayerWeightsAt( hit._point._x, hit._point._z );
                uint32                    heaviest  = 0;
                float32                   bestValue = weights.get( 0 );
                for ( uint32 layer = 1; layer < SurfaceLayerWeights::kLayerCount; ++layer )
                {
                    if ( weights.get( layer ) > bestValue )
                    {
                        bestValue = weights.get( layer );
                        heaviest  = layer;
                    }
                }
                const vector<TerrainLayer>& listLayer = pTerrain->getLayers();
                if ( heaviest >= listLayer.size() || listLayer[heaviest]._physicsMaterial.empty() )
                    return;
                inoutSample._material     = listLayer[heaviest]._physicsMaterial;
                inoutSample._wetness      = MathUtil::max( inoutSample._wetness, listLayer[heaviest]._wetness );
                inoutSample._terrainLayer = static_cast<uint8>( heaviest );
                inoutSample._source       = SurfaceSource::TerrainLayer;
            }

            /** @brief 맞은 바디의 선속도입니다(바디가 없거나 씬이 없으면 0). */
            static float3 getBodyVelocity( const GameObjectManager& manager, const CharacterHitResult& hit )
            {
                if ( hit._body.isValid() == false )
                    return float3{};
                const ScenePhysicsSubsystem& physics = manager.getSubsystem<sw::ScenePhysicsSubsystem>();
                if ( hit._bIs2D )
                {
                    const IPhysicsScene2D* pScene2D = physics.findScene2D();
                    const float2           velocity = pScene2D != nullptr ? pScene2D->getLinearVelocity( hit._body ) : float2{};
                    return float3::fromPlanar( velocity );
                }
                const IPhysicsScene3D* pScene3D = physics.findScene3D();
                return pScene3D != nullptr ? pScene3D->getLinearVelocity( hit._body ) : float3{};
            }
        };
    } // namespace

    bool SurfaceSample::trySampleBelow( GameObjectManager& manager, const SurfaceTypeCatalog& table, const float3& from, const float3& to, uint64 ignoreObjectID, bool bIs2D,
                                        SurfaceSample& outSample )
    {
        const float3           direction = to - from;
        const float32          distance  = direction.getLength();
        const PhysicsLayerMask layerMask = manager.getSubsystem<sw::ScenePhysicsSubsystem>().getGroundQueryLayerMask(); // 발 밑 표면은 걸을 수 있는 세계다
        CharacterHitResult     hit;
        const bool             bHit = bIs2D ? CharacterHitResult::raycast2D( manager, from, direction, distance, layerMask, ignoreObjectID, hit )
                                            : CharacterHitResult::raycast3D( manager, from, direction, distance, layerMask, ignoreObjectID, hit );
        return bHit && tryResolveHit( manager, table, hit, outSample );
    }

    hashed_string SurfaceSample::resolveMaterialName( const GameObjectManager& manager, const hashed_string& material )
    {
        if ( material.empty() == false )
            return material;
        const PhysicsSettings* pSettings = manager.getSubsystem<sw::ScenePhysicsSubsystem>().findSettings();
        return pSettings != nullptr ? pSettings->_defaultMaterial : hashed_string{};
    }

    bool SurfaceSample::tryResolveHit( GameObjectManager& manager, const SurfaceTypeCatalog& table, const CharacterHitResult& hit, SurfaceSample& outSample )
    {
        SurfaceSample sample;
        sample._point           = hit._point;
        sample._normal          = hit._normal;
        sample._objectID        = hit._pObject != nullptr ? hit._pObject->getObjectID() : 0;
        sample._surfaceVelocity = SurfaceSampleInternal::getBodyVelocity( manager, hit );
        sample._material        = resolveMaterialName( manager, hit._material );
        sample._wetness         = table.readGroundWetness();
        if ( hit._bIs2D == false )
        {
            SurfaceSampleInternal::applyTerrainLayer( manager, hit, sample );
            // 물은 바닥 위에 있다 — 바닥 점이 수면 아래면 발은 물속이다(깊이로 침수 정도를 낸다).
            float32                   depth  = 0.0f;
            const WaterBodyComponent* pWater = WaterBodyComponent::findUnderwaterAt( manager, hit._point, depth );
            if ( pWater != nullptr )
            {
                sample._material   = pWater->getSurfaceType().empty() ? table._waterType : pWater->getSurfaceType(); // 용암 호수는 같은 물 질의에 제 종류를 낸다
                sample._waterDepth = depth;
                sample._wetness    = 1.0f;
                sample._source     = SurfaceSource::Water;
            }
        }
        sample._pType = table.findType( sample._material );
        if ( sample._pType == nullptr )
        {
            const string_view name( sample._material.c_str() );
            SW_LOG_ERROR_ONCE_FOR_ID( "Surface.TypeMissing", name, "Surface '%#' (%#) has no surface type in the surface types table - add one (footsteps and footprints skip it)",
                                      sample._material.c_str(), EnumNameCache::getEnumName( sample._source ) );
            return false;
        }
        outSample = sample;
        return true;
    }
} // namespace sw
