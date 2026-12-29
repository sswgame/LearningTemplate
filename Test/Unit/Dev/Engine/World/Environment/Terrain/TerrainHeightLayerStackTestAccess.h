/**
 * @file TerrainHeightLayerStackTestAccess.h
 * @brief 테스트가 `TerrainHeightLayerStack` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Engine/World/Environment/Terrain/TerrainHeightLayerStack.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "TerrainHeightLayerStackTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TerrainHeightLayerStackTestAccess @brief `TerrainHeightLayerStack` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TerrainHeightLayerStackTestAccess
    {
        static constexpr const utf8* kListLayerField = "_listLayer";
        static constexpr const utf8* kFindMutable = "findMutable";
        static constexpr const utf8* kRemoveLayer = "removeLayer";

        static const vector<TerrainHeightLayer>& getLayers( const TerrainHeightLayerStack& self ) { return test::ReflectedFieldRead::readReference<vector<TerrainHeightLayer>>( self, kListLayerField ); }

        static const TerrainHeightLayerStack* find( const TerrainComponent& terrain )
        {
            return test::ReflectedMethod<TerrainHeightLayerStack*( const TerrainComponent& )>::callStatic<TerrainHeightLayerStack>( kFindMutable, terrain );
        }
        static bool removeLayer( TerrainComponent& terrain, const void* pSource ) { return test::ReflectedMethod<bool( TerrainComponent&, const void* )>::callStatic<TerrainHeightLayerStack>( kRemoveLayer, terrain, pSource ); }
    };
} // namespace sw
