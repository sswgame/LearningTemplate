#include "pch.h"

#include "Game/Framework/Runtime/World/Environment/WeatherShelter.h"

#include "Core/Base/Macros.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct WeatherShelterInternal
        {
            /** @brief 열린 하늘을 재는 방향입니다 — 위와 고도 45 도 네 방위(단위 벡터). */
            static constexpr float32 kDiagonal        = 0.70710678f;
            static constexpr float32 kArrSkyRay[5][3] = {
                {      0.0f,      1.0f,       0.0f},
                { kDiagonal, kDiagonal,       0.0f},
                {-kDiagonal, kDiagonal,       0.0f},
                {      0.0f, kDiagonal,  kDiagonal},
                {      0.0f, kDiagonal, -kDiagonal},
            };
        };
    } // namespace

    bool WeatherShelter::isSkyBlocked( const GameObjectManager& manager, const float3& position, const float3& direction, float32 distance, uint64 ignoreObjectID )
    {
        const ScenePhysicsSubsystem& physics = manager.getSubsystem<ScenePhysicsSubsystem>();
        if ( physics.findScene3D() == nullptr )
            return false; // 물리 씬이 없으면 가리는 것도 없다
        static const hashed_string         s_skyChannel( "Sky" );
        const optional<PhysicsQueryFilter> filter = physics.makeTraceFilter( s_skyChannel ); // 채널이 없으면 오류는 `makeTraceFilter` 가 남긴다
        CharacterHitResult                 blocker;
        return filter.has_value() && CharacterHitResult::raycast3D( manager, position, direction, distance, filter->_layerMask, ignoreObjectID, blocker );
    }

    bool WeatherShelter::isSheltered( const GameObjectManager& manager, const float3& position, float32 distance, uint64 ignoreObjectID )
    {
        return isSkyBlocked( manager, position, float3{ 0.0f, 1.0f, 0.0f }, distance, ignoreObjectID );
    }

    float32 WeatherShelter::computeSkyOpenness( const GameObjectManager& manager, const float3& position, float32 distance )
    {
        uint32 openCount = 0;
        for ( const float32( &ray )[3] : WeatherShelterInternal::kArrSkyRay )
        {
            if ( isSkyBlocked( manager, position, float3{ ray[0], ray[1], ray[2] }, distance, 0 ) == false )
                ++openCount;
        }
        return static_cast<float32>( openCount ) / static_cast<float32>( SW_COUNT_OF( WeatherShelterInternal::kArrSkyRay ) );
    }
} // namespace sw
