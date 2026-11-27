/**
 * @file SplineRoadBuilder.h
 * @brief 스플라인 길(`SplineRoadComponent`)의 메시 · 지형 레이어 짓기와, 그것을 쓰는 두 자리(에디터 미리보기 · 씬 쿠킹 변환)입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포 구성에 없다.
 * @details 미리보기는 `ISplineRoadPreview` 로, 쿠킹 변환은 `SceneCookTransform` 목록(이름 `kCookTransformName`)으로 이 파일의 .cpp 가 정적 등록한다.
 *          쿠킹 변환은 씬의 길마다 구운 메시의 구간(`makeBakedSectionName`)과 삼각 메시 충돌(`RigidBodyComponent`, 정적)을 적고, 곁 출력 작업이 씬의 길 전부를
 *          파일 하나(`<씬>.road.mesh`)로 굽는다. 언리얼 Landscape Spline 을 쿠킹 때 스태틱 메시로 굽는 자리와 같다(HLOD 메시 쿠커와 같은 두 작업 꼴).
 *          한계: 씬 문서에 엔티티로 적힌 길만 굽는다. 중첩 씬 · 프리팹 안의 길은 구운 메시가 없어 배포에서 오류로 멈춘다(`SplineRoadComponent.NotBaked`).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/Types.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Scene/Dev/SceneCookTransform.h"

namespace sw
{
    class SplinePath;
    class TerrainHeightfield;

    struct MeshAssetData;
    struct SceneDocument;
    struct SceneEngineSubsystems;
    struct SplineRoadSection;
    struct SplineRoadShape;
    struct TerrainHeightLayer;

    /** @struct SplineRoadBuilder @brief 파일 머리말 참고(전부 static). */
    struct SplineRoadBuilder
    {
        /** @brief 단면 한 장의 정점 수입니다. 단면은 꺾인 선분 아홉이고 선분마다 두 정점이라 면마다 노멀이 따로다. */
        static constexpr uint32 kProfileVertexCount = 18;
        /** @brief 씬 쿠킹 변환의 이름(쿠킹 작업 이름 · 코드 지문 키)입니다. */
        static constexpr const utf8* kCookTransformName = "SceneSplineRoad";
        /** @brief 쿠킹한 씬 옆 구운 길 메시의 꼬리입니다. */
        static constexpr const utf8* kBakedMeshSuffix = ".road.mesh";

        /** @brief 비율 @p fraction 이 구간 @p section 안이면 true 입니다(끝을 넘어 감긴 구간을 허용합니다). */
        static bool isInSection( const SplineRoadSection& section, float32 fraction );
        /** @brief 뱅크 조절점이 비율 오름차순이면 true 입니다. 메시 짓기 · 깎기가 어긋난 순서를 거절한다(조용히 정렬하지 않는다). */
        static bool hasOrderedBankPoints( const SplineRoadShape& shape );
        /** @brief 곡선 비율 @p fraction 의 뱅크 각(라디안)입니다. 조절점이 없으면 0, 하나면 그 값이고, 닫힌 곡선이면 끝과 처음 사이도 섞습니다. */
        static float32 computeBankAngle( const SplineRoadShape& shape, float32 fraction, bool bClosed );
        /** @brief 곡선 비율 @p fraction 의 머티리얼 슬롯입니다. 덮는 구간이 없으면 0, 겹치면 앞의 구간입니다. */
        static uint32 findMaterialSlot( const SplineRoadShape& shape, float32 fraction );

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

        /** @brief 파일 id @p fileID 인 길 엔티티가 구운 메시에서 쓰는 구간 이름입니다(길 전체). 슬롯 k 는 `<이름>_slot<k>` 입니다. */
        static hashed_string makeBakedSectionName( uint64 fileID );
        /**
         * @brief 쿠킹 변환의 문서 고치기입니다. 길 엔티티마다 길 컴포넌트에 구운 메시 @p outputID 와 구간을 적고, 같은 오브젝트에 정적 삼각 메시 충돌(`SplineRoadCollision`)을 더합니다.
         * @details 메시 컴포넌트의 메시는 적지 않는다 — 쿠킹이 문서를 지을 때 아직 없는 파일을 읽게 된다. 길이 시작할 때 건다(`SplineRoadComponent::onBeginPlay`).
         * @return 길 엔티티의 상태를 읽지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool bakeSceneDocument( SceneDocument& inoutDoc, string_view outputID );
        /** @brief 쿠킹 변환의 곁 출력입니다. 원본 씬 @p scenePath 의 길을 모두 지어 파일 하나에 씁니다. 길이 없으면 건너뛰고, 지을 수 없는 길이 있으면 오류다. */
        static SceneCookOutputResult writeBakedMesh( const SceneEngineSubsystems& services, const AbsolutePath& scenePath, const AbsolutePath& outputPath );
    };
} // namespace sw
