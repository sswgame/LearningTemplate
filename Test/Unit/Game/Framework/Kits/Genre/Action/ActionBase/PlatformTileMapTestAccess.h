/**
 * @file PlatformTileMapTestAccess.h
 * @brief 테스트가 `PlatformTileMap` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/PlatformerMotor2D.h"

#if defined( SW_SHIPPING )
    #error "PlatformTileMapTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PlatformTileMapTestAccess @brief `PlatformTileMap` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PlatformTileMapTestAccess
    {
        static bool initialize( PlatformTileMap& self, int32 width, int32 height, float32 tileSize, const float2& origin ) { return self.initialize( width, height, tileSize, origin ); }
    };
} // namespace sw
