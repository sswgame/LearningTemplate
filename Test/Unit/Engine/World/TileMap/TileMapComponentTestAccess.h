/**
 * @file TileMapComponentTestAccess.h
 * @brief 테스트가 `TileMapComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Container/map.h"
#include "Core/Container/vector.h"

#include "Engine/World/TileMap/TileMapComponent.h"

#if defined( SW_SHIPPING )
    #error "TileMapComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TileMapComponentTestAccess @brief `TileMapComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TileMapComponentTestAccess
    {
        static const vector<PhysicsBodyHandle>& getChunkBodies( const TileMapComponent& self ) { return self._listChunkBody; }
        static void                             setTileMapData( TileMapComponent& self, const TileMapData& map, shared_ptr<const TileSetAsset> pTileSet ) { self.setTileMapData( map, std::move( pTileSet ) ); }
        static bool                             setTileBrush( TileMapComponent& self, int32 x, int32 y, string_view brushName ) { return self.setTileBrush( x, y, brushName ); }
    };
} // namespace sw
