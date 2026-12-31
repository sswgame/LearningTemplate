/**
 * @file SplineRoadBuilder.h
 * @brief 스플라인 길(`SplineRoadComponent`)의 메시 · 지형 레이어 짓기와, 그것을 쓰는 두 자리(에디터 미리보기 · 씬 쿠킹 변환)입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포 구성에 없다.
 * @details 미리보기는 `ISplineRoadPreview` 로, 쿠킹 변환은 `SceneCookProcessor` 목록(쿠커 `kCookTransform`)으로 이 파일의 .cpp 가 정적 등록한다.
 *          쿠킹 변환은 둘이다. 하나는 쿠킹본(씬 · 프리팹)의 길마다 구운 메시의 구간(`makeBakedSectionName`)을 적고, 다른 하나는 같은 구간의 삼각 메시 충돌(`RigidBodyComponent`, 정적)을 붙인다.
 *          곁 출력 작업이 그 길 전부를 메시 하나(`<씬>.scene.road.mesh` · `<프리팹>.prefab.road.mesh`)와 충돌 에셋 하나(`….road.meshcollision`)로 굽는다. 변환 하나가 곁 출력 하나라 둘로 나눈다.
 *          언리얼 Landscape Spline 을 쿠킹 때 스태틱 메시로 굽는 자리와 같다(HLOD 메시 쿠커와 같은 두 작업 꼴).
 *          씬 엔티티로 굽히는 길(프리팹 인스턴스 루트 · 중첩 씬 멤버 포함)은 씬 쿠킹이, 실행 때 쿠킹된 프리팹에서 스폰되는 부품의 길은 프리팹 쿠킹이 굽는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Tools/Cook/Interface/SceneCookProcessor.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class SplinePath;
    class TerrainHeightfield;

    struct MeshAssetData;
    struct SplineRoadSection;
    struct SplineRoadShape;
    struct TerrainHeightLayer;

    /** @struct SplineRoadBuilder @brief 파일 머리말 참고(전부 static). */
    REFLECT( DevReflect )
    struct SplineRoadBuilder
    {
        REFLECT_BODY( DevReflect );
        /** @brief 단면 꺾은선의 점 수입니다(선분 아홉). */
        static constexpr uint32 kProfilePointCount = 10;
        /** @brief 단면 한 장의 정점 수입니다. 선분마다 두 정점이라 면마다 노멀이 따로다. */
        static constexpr uint32 kProfileVertexCount = ( kProfilePointCount - 1 ) * 2;
        /** @brief 씬 쿠킹 변환의 쿠커(쿠킹 작업 · 표의 이름과 코드 지문 키)입니다. */
        static constexpr CookerID kCookTransform = CookerID::SceneSplineRoad;
        /** @brief 쿠킹한 씬 옆 구운 길 메시의 꼬리입니다. */
        static constexpr const utf8* kBakedMeshSuffix = ".road.mesh";
        /** @brief 길 충돌 쿠킹 변환의 쿠커입니다. */
        static constexpr CookerID kCollisionCookTransform = CookerID::SceneSplineRoadCollision;
        /** @brief 쿠킹한 씬 옆 길 충돌 에셋(`MeshCollisionAsset`)의 꼬리입니다. */
        static constexpr const utf8* kBakedCollisionSuffix = ".road.meshcollision";

        /**
         * @brief @p path(메시 로컬)를 따라 길 메시를 @p outData 에 짓습니다. 단면 간격으로 고리를 놓고, 닫힌 곡선은 처음 고리를 끝 거리에 한 번 더 놓아 UV 가 이어집니다.
         * @details v 는 호 길이 ÷ 타일 길이, u 는 단면을 따라 잰 길이 ÷ 타일 길이다(경계석 옆면도 늘어나지 않는다). 구간은 머티리얼 슬롯마다 하나(`slot<k>`)이고 쓰는 슬롯만 넣는다.
         * @return 곡선이 비었거나 간격 · 폭이 0 이하이거나 뱅크 조절점 순서가 어긋나면 false 이고 @p outData 는 비어 있습니다.
         */
        [[nodiscard]] static bool buildMesh( const SplinePath& path, const SplineRoadShape& shape, MeshAssetData& outData );
        /**
         * @brief 길 아래를 길 높이로 덮는 지형 높이 레이어(`TerrainHeightBlend::Replace`)를 @p heightfield 의 배치로 짓습니다. 길 위는 마스크 1, 경계 바깥 @p falloffWidth(m) 안은 1 에서 0 으로 섞입니다.
         * @details 월드 곡선 @p worldPath 의 호 길이 표 구간마다 닿는 샘플만 돌며 수평으로 가장 가까운 구간(`SplinePath::projectFlatOnSpan`)을 고르고, 옆 거리와 뱅크로 길 높이를 구한다
         *          (비용은 길 둘레 넓이에 비례한다). 열린 곡선의 끝 너머는 덮지 않는다. `_pSource` 는 부른 쪽이 채운다.
         * @return 높이장이 없거나 곡선이 비었거나 뱅크 조절점 순서가 어긋나면 false 입니다.
         */
        [[nodiscard]] static bool buildTerrainLayer( const SplinePath& worldPath, const SplineRoadShape& shape, float32 falloffWidth, const TerrainHeightfield& heightfield, TerrainHeightLayer& outLayer );

        /** @brief 쿠킹 키 @p key(씬 엔티티 파일 id · 프리팹 부품 번호)인 길이 구운 메시에서 쓰는 구간 이름입니다(길 전체). 슬롯 k 는 `<이름>_slot<k>` 입니다. */
        static hashed_string makeBakedSectionName( uint64 key );

        /** @brief 지형 깎기 쿠킹 변환의 쿠커입니다. 길보다 뒤에 돈다(이름순). */
        static constexpr CookerID kTerrainCookTransform = CookerID::SceneTerrainLayers;
        /** @brief 쿠킹한 씬 옆 깎은 높이장의 꼬리입니다. */
        static constexpr const utf8* kCookedHeightfieldSuffix = ".cooked.heightfield";

    private:
        /** @brief 곡선 비율 @p fraction 의 뱅크 각(라디안)입니다. 조절점이 없으면 0, 하나면 그 값이고, 닫힌 곡선이면 끝과 처음 사이도 섞습니다. */
        FUNCTION( TestCallable )
        static float32 computeBankAngle( const SplineRoadShape& shape, float32 fraction, bool bClosed );
        /** @brief 곡선 비율 @p fraction 의 머티리얼 슬롯입니다. 덮는 구간이 없으면 0, 겹치면 앞의 구간입니다. */
        FUNCTION( TestCallable )
        static uint32 findMaterialSlot( const SplineRoadShape& shape, float32 fraction );
    };
} // namespace sw
