/**
 * @file WaterSurfaceBuilder.h
 * @brief 물(`WaterBodyComponent`)의 수면 메시 짓기와, 그것을 쓰는 두 자리(미리보기 창구 · 씬 쿠킹 변환)입니다. 개발 전용 폴더라 배포 구성은 짓지 않는다.
 * @details 미리보기는 `IWaterSurfacePreview` 로, 쿠킹 변환은 `SceneCookProcessor` 목록(쿠커 `kCookTransform`)으로 이 파일의 .cpp 가 정적 등록한다.
 *          쿠킹 변환은 쿠킹본(씬 · 프리팹)의 물마다 구운 수면의 구간을 적고, 곁 출력 작업이 그 물 전부를 파일 하나(`<씬>.scene.water.mesh`)로 굽는다.
 *          언리얼 Water 의 수면 메시를 쿠킹 때 굽는 자리다. 깊이(정점 색 알파)는 쿠킹 씬의 지형(길 높이 레이어까지 얹힌 값)에서 굽는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/World/Scene/SceneCookProcessor.h"

namespace sw
{
    class GameObject;
    class TerrainHeightfield;
    class WaterBodyComponent;

    struct MeshAssetData;

    /** @struct WaterSurfaceBuilder @brief 파일 머리말 참고(전부 static). */
    struct WaterSurfaceBuilder
    {
        /** @brief 씬 쿠킹 변환의 쿠커(쿠킹 작업 · 표의 이름과 코드 지문 키)입니다. */
        static constexpr CookerID kCookTransform = CookerID::SceneWaterSurface;
        /** @brief 쿠킹본 옆 구운 수면 메시의 꼬리입니다. */
        static constexpr const utf8* kBakedMeshSuffix = ".water.mesh";
        /** @brief 강의 길이 방향 샘플 수 상한(점 사이마다 하나씩 더 생길 수 있다)입니다. 넘는 강은 셀 크기보다 넓은 간격으로 뽑는다(호수 격자의 한 변 상한과 같은 까닭). */
        static constexpr uint32 kMaxRiverSampleCount = 4096;

        /**
         * @brief @p water 의 수면을 오너 원점 @p origin 기준 로컬 기하로 @p outData 에 짓습니다(합친 정점 · 인덱스, 탄젠트 포함, 구간 없음).
         * @details 호수는 사각 격자, 강은 경로를 셀 크기 간격으로 다시 뽑은 띠다. 정점 색 rg 는 흐름 방향(강), a 는 @p pTerrain 아래로 잰 깊이(없으면 깊은 물)다.
         * @return 강 점이 둘 미만이면 false 이고 @p outData 는 비어 있습니다.
         */
        [[nodiscard]] static bool buildSurface( const WaterBodyComponent& water, const float3& origin, const TerrainHeightfield* pTerrain, MeshAssetData& outData );

        /** @brief 쿠킹 키 @p key 인 오브젝트의 @p index 번째 물이 구운 수면에서 쓰는 구간 이름입니다. */
        static hashed_string makeBakedSectionName( uint64 key, uint32 index );
        /** @brief 쿠킹 변환의 오브젝트 고치기입니다. 물마다 구운 수면 @p outputID 와 구간을 적습니다. 물이 없으면 `Unchanged` 입니다. */
        static SceneCookProcessorResult bakeObject( GameObject& object, uint64 key, string_view outputID );
        /** @brief 쿠킹 변환의 곁 출력입니다. 대상 오브젝트의 물을 모두 지어 파일 하나에 씁니다. 물이 없으면 건너뛰고, 지을 수 없는 물이 있으면 오류다. */
        static CookOutputResult writeBakedSurface( const vector<SceneCookObject>& objectList, const AbsolutePath& outputPath );
    };
} // namespace sw
