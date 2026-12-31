/**
 * @file SurfaceDeformLayerTestAccess.h
 * @brief 표면 변형 층(`SurfaceDeformLayer`)과 서브시스템의 비공개 칸을 테스트가 읽는 자리입니다. 칸의 값은 GPU 에만 있어 층이 정한 것(타일 · 자국 · 작업 버퍼)을 본다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Environment/SceneEnvironmentSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceDeformBinding.h"
#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"

namespace sw::test
{
    /** @brief 층의 렌더 쪽 칸을 `PROPERTY( NoSave )` 개발 구성 칸으로 읽습니다. */
    struct SurfaceDeformLayerTestAccess
    {
        static const vector<SurfaceDeformLayer::Tile>& getTiles( const SurfaceDeformLayer& layer ) { return ReflectedFieldRead::readReference<vector<SurfaceDeformLayer::Tile>>( layer, "_listTile" ); }
        /** @brief 마지막으로 꺼낸 프레임의 자국입니다(붙잡은 도장이 뒤). */
        static const vector<SurfaceDeformLayer::Mark>& getMarks( const SurfaceDeformLayer& layer ) { return ReflectedFieldRead::readReference<vector<SurfaceDeformLayer::Mark>>( layer, "_listMark" ); }
        /** @brief 마지막으로 정한 작업 버퍼의 원소입니다. */
        static const vector<float4>& getJobElements( const SurfaceDeformLayer& layer ) { return ReflectedFieldRead::readReference<vector<float4>>( layer, "_listJobElement" ); }

        /** @brief 풀이 잡아 둔 타일(자국이 남은 타일) 수입니다. */
        static uint32 countTiles( const SurfaceDeformLayer& layer )
        {
            uint32 count = 0;
            for ( const SurfaceDeformLayer::Tile& tile : getTiles( layer ) )
            {
                count += tile._bUsed ? 1u : 0u;
            }
            return count;
        }
        /** @brief 층의 칸 격자에서 타일 (@p tileX, @p tileZ) 입니다. 풀에 없으면 nullptr 입니다. */
        static const SurfaceDeformLayer::Tile* findTile( const SurfaceDeformLayer& layer, int32 tileX, int32 tileZ )
        {
            return VectorUtil::findIf( getTiles( layer ), [tileX, tileZ]( const SurfaceDeformLayer::Tile& tile )
            { return tile._bUsed && tile._tileX == tileX && tile._tileZ == tileZ; } );
        }
    };

    /** @brief 표면 변형 서브시스템의 비공개 칸과, 렌더러가 받을 층을 읽습니다. */
    struct SurfaceDeformSubsystemTestAccess
    {
        static uint32 getRippleCount( const SurfaceDeformSubsystem& deform ) { return ReflectedFieldRead::read<uint32>( deform, "_rippleCount" ); }

        /** @brief 씬을 @p deltaTime 만큼 진행하고 렌더러가 받을 층을 꺼냅니다. 찍은 적이 없으면 빈 값입니다. */
        static SurfaceDeformBinding advance( GameObjectManager& manager, float32 deltaTime )
        {
            manager.getSubsystem<SurfaceDeformSubsystem>().update( GameSeconds{ deltaTime } );
            SurfaceDeformBinding binding;
            (void)manager.getSubsystem<SceneEnvironmentSubsystem>().tryGetSurfaceDeform( binding );
            return binding;
        }
        /** @brief 지금까지 찍은 자국입니다(디스패치하지 않으므로 층마다 한 번만 부른다). */
        static vector<SurfaceDeformLayer::Mark> takeMarks( GameObjectManager& manager )
        {
            const SurfaceDeformBinding binding = advance( manager, 0.0f );
            if ( binding._pLayer == nullptr )
                return {};
            binding._pLayer->beginFrame( binding._frameSerial, true );
            return SurfaceDeformLayerTestAccess::getMarks( *binding._pLayer );
        }
    };
} // namespace sw::test
