/**
 * @file SlicedSpriteDef.h
 * @brief 9-슬라이스(Sliced)와 타일(Tiled) 스프라이트 메시를 만들고 공유합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Graphics/Mesh/MeshVertex.h"

namespace sw
{
    class AssetCacheBase;
    class Mesh;

    /**
     * @struct SW_API SlicedSpriteDef
     * @brief 9-슬라이스와 타일 메시 하나를 정하는 값입니다. 같은 값이면 같은 메시를 공유합니다(`SlicedSpriteDef::acquireSlicedMesh`).
     * @details 테두리는 프레임에 대한 비율(0..1)이며 (왼쪽, 아래, 오른쪽, 위) 순서입니다. 스프라이트의 자연 크기는 단위 사각형(1 × 1)이므로
     *          테두리의 월드 크기도 그 비율과 같습니다. 크기를 바꿔도 모서리는 자연 크기에서 보이던 크기로 남고, 가운데만 늘어나거나(Sliced) 반복됩니다(Tiled).
     */
    struct SlicedSpriteDef
    {
        float2 _size{ 1.0f, 1.0f };               ///< 월드(로컬) 크기입니다. 폭과 높이 순서입니다
        float4 _border{ 0.0f, 0.0f, 0.0f, 0.0f }; ///< (왼쪽, 아래, 오른쪽, 위) 프레임 비율
        uint8  _bTiled{ SW_FALSE };               ///< 가운데와 변을 늘리지 않고 자연 크기로 반복합니다

        bool operator==( const SlicedSpriteDef& other ) const;
        /** @brief 메시 캐시의 키 해시입니다(값의 비트를 섞는다, `DefaultHash` 가 부른다). */
        size_t computeHash() const;

        // 9-슬라이스와 타일 스프라이트의 정점을 만듭니다. 유니티의 `SpriteRenderer.drawMode`(Sliced, Tiled), Godot 의 `NinePatchRect` 에 해당합니다.
        // 정점 규약은 내장 도형 "Sprite"(`PrimitiveMeshBuilder.cpp` 의 `createBuiltinSprite`)와 같습니다. XY 평면에 앞면(-Z 노멀)과 그것을 X 로 거울에 비친 뒷면(+Z 노멀)이 같은 UV 를 쓰므로
        /** @brief 한 축의 타일 수 상한입니다. 넘으면 타일을 더 만들지 않고 마지막 타일을 늘려 채웁니다. 정점 수를 제한하기 위해서입니다. */
        static constexpr uint32 kMaxTileCountPerAxis = 64;

        /**
         * @brief 한 축의 길이 @p length 가 두 테두리 합보다 작으면 테두리를 비율대로 줄입니다. 모서리 텍스처는 그대로 다 보인다(유니티 9-slice 와 같다).
         * @details 월드 9-slice 메시와 캔버스 9-slice 가 함께 쓴다.
         */
        static void fitBordersToLength( float32 length, float32& inoutStart, float32& inoutEnd );

        /** @brief 앞면과 뒷면 삼각형 목록(인덱스 없음)을 만듭니다. 앞면이 먼저이고 사각형마다 정점이 여섯 개입니다. */
        static void makeSlicedVertices( const SlicedSpriteDef& desc, vector<MeshVertex>& outListVertex );

        /**
         * @brief 같은 값의 메시를 공유합니다. 없으면 만듭니다. 여러 스레드에서 불러도 됩니다(내부에서 잠급니다).
         * @details 캐시는 약한 참조입니다(`PrimitiveMeshBuilder::acquirePrimitive` 와 같은 구조). 마지막 스프라이트가 놓으면 메시도 사라집니다.
         *          같은 크기와 테두리의 패널은 메시가 하나이므로 한 배치로 묶입니다.
         */
        static shared_ptr<Mesh> acquireSlicedMesh( const SlicedSpriteDef& desc );
    };
} // namespace sw
