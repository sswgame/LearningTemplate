/**
 * @file PrimitiveMeshBuilder.h
 * @brief 내장 도형 생성기입니다. 큐브, 쿼드, 평면, 구, 실린더, 캡슐, 원뿔을 만듭니다.
 *
 * [왜 Mesh 가 아닌가]
 * `Mesh` 가 책임지는 것은 정점 버퍼와 그 수명입니다. 어떤 기하를 만들지는 다른 일이고, 도형이
 * 늘어날 때마다 리소스 클래스가 커질 이유가 없습니다. `MaterialPacking` · `MaterialXML` 이 `Material` 옆에 따로 있는 것과
 * 같은 이유입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class AssetCacheBase;
    class Mesh;

    /**
     * @enum PrimitiveVertexColor
     * @brief 내장 도형의 정점 색입니다. 셰이더는 정점 색에 머티리얼 색을 곱합니다.
     */
    ENUM()
    enum class PrimitiveVertexColor : uint8
    {
        White,      ///< 모두 1입니다. 머티리얼 색이 그대로 보입니다. 게임, 씬, 에디터가 쓰는 도형입니다(상용 엔진의 기본 도형과 같습니다)
        Diagnostic, ///< 면마다 다른 색, 노멀에서 뽑은 음영, 평면의 바둑판 무늬를 씁니다. 어느 면, 어느 칸인지 이미지에서 읽히게 하는 검증용입니다(벤치와 렌더 테스트)
    };

    /**
     * @struct PrimitiveMeshBuilder
     * @brief 원점 중심 단위 도형을 만듭니다. 같은 정점은 합쳐 인덱스 삼각형으로 냅니다(`Mesh::setTriangleListWelded`).
     * @note 감김은 바깥을 향합니다(이 엔진의 앞면 규약). 뒤집히면 후면 컬링에 화면에서 사라지므로
     *       `MeshPrimitiveTest.PrimitivesAreClosedAndOutwardFacing` 이 그것을 고정합니다.
     * @note `createBuiltinCube` · `createBuiltinPlane` 은 검증용 색(`PrimitiveVertexColor::Diagnostic`)으로 만듭니다. 게임과 씬이 쓰는 이름 기반 함수
     *       (`createPrimitive`, `getOrCreatePrimitive`)는 기본이 흰색입니다. 검증 색이 게임에 섞이면 회색으로 칠한 벽이 면마다 초록과 주황이 됩니다.
     * @note 나머지 도형(쿼드 · 스프라이트 · 구 · 실린더 · 캡슐 · 원뿔 · 풀 포기)은 이름으로만 짓는다. 분할 수는 고정이고, 이름과 생성 식은 `SW_BUILTIN_MESH_LIST` 가 함께 든다.
     */
    struct SW_API PrimitiveMeshBuilder
    {
        /** @brief 메시를 짓는 동안의 할당 태그입니다(기본 도형 · 스프라이트 메시 — 두 캐시 정책의 `kMemoryTag` 가 이 값이다). */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Mesh;

        /** @brief 원점 중심 단위 큐브입니다(범위 [-0.5,0.5], 면별 색). */
        static shared_ptr<Mesh> createBuiltinCube();
        /**
         * @brief 위를 향한 바닥 평면입니다(XZ, 한 변 1). 그림자를 받아서 보여 주는 면입니다.
         * @param segmentCount 한 변의 분할 수(최소 1). 나누는 이유는 정점 색과 조명이 정점 단위로
         *        보간되기 때문입니다. 한 장짜리 쿼드는 네 꼭짓점 사이가 선형으로 늘어나 빛이 뭉개집니다.
         * @note 면은 로컬 `y = 0` 이고 노멀은 +Y 입니다. 노멀은 정점이 가지고 있습니다.
         */
        static shared_ptr<Mesh> createBuiltinPlane( uint32 segmentCount = 8 );
        /** @brief 내장 도형 "PlaneDense" 의 분할 수입니다 — 표면 변형 층(발자국 · 바퀴 자국)을 정점으로 내리는 지면이라 한 변 4 m 에서 칸이 3 cm 쯤이다. */
        static constexpr uint32 kDensePlaneSegmentCount = 128;

        /**
         * @brief 프리미티브 id 로 내장 도형을 새로 만듭니다.
         * @details 비었거나 "Cube" 면 큐브, "Quad" 면 쿼드, "Sprite" 면 양면 스프라이트 사각형, "Plane" 면 바닥 평면, "PlaneDense" 면 촘촘한 바닥 평면(`kDensePlaneSegmentCount`),
         *          "Sphere", "Cylinder", "Capsule", "Cone" 은 각각의 곡면 도형, "GrassClump" 는 풀 한 포기입니다. 철자 그대로만 받고(별칭 · 대소문자 무시 없음) 모르면 nullptr 입니다.
         *          씬 XML 의 `_meshID` 와 벤치의 도형 섞기가 같은 이름을 씁니다. 정점 색은 @p vertexColor 입니다(기본 흰색이며 게임이 쓰는 색입니다).
         */
        static shared_ptr<Mesh> createPrimitive( string_view meshID, PrimitiveVertexColor vertexColor = PrimitiveVertexColor::White );

        /**
         * @brief 프리미티브 id 로 공유되는 내장 도형을 반환합니다. 같은 id 면 같은 객체입니다.
         *
         * @details 반환받은 메시를 고치지 마십시오. 씬 전체가 그 하나를 공유합니다. 자기만의
         *          기하가 필요하면 `createPrimitive`(매번 새로 만듭니다)나 개별 `createXxx` 를 쓰십시오.
         *
         *          씬에서 온 `MeshComponent` 는 모두 이쪽을 씁니다. 주의: 컴포넌트마다 `createPrimitive` 로
         *          자기 Mesh 객체를 따로 만들면, 배치 키가 메시 포인터라 같은 큐브 8000개가 배치 8000개로
         *          나뉘고 GPU 정점 버퍼도 8000개가 됩니다.
         *
         *          캐시는 `weak_ptr` 이라 아무도 안 쓰면 알아서 사라집니다. 그리는 실행은 `SceneRHISubsystem` 이 장치가 붙어 있는 동안
         *          모두 쥐므로(`collectSharedPrimitives`) 플레이 중에는 이미 올라간 메시를 받습니다. 정점 색은 흰색입니다(`PrimitiveVertexColor::White`).
         */
        static shared_ptr<Mesh> getOrCreatePrimitive( string_view meshID );
        /**
         * @brief 내장 도형을 모두 `getOrCreatePrimitive` 로 받아 @p outListMesh 에 더합니다. 워커에서 부르면 GPU 버퍼까지 만듭니다(`MeshCache::initRHIOnWorker`).
         * @details 받은 쪽이 쥐는 동안 월드가 바뀌어도 사라지지 않는다. 언리얼의 기본 도형도 엔진이 쥔 에셋이라 처음 쓰는 프레임에 짓지 않는다.
         */
        static void collectSharedPrimitives( vector<shared_ptr<Mesh>>& outListMesh );
    };
} // namespace sw
