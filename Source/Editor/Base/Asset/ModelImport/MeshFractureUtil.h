/**
 * @file MeshFractureUtil.h
 * @brief 닫힌 메시를 보로노이 셀로 쪼갭니다. 시드 점을 배치하고(고르게, 맞은 지점 둘레, 평면 조각), 셀마다 메시를 평면으로 잘라 안쪽 면을 막습니다.
 *        조각마다 볼록 껍질, 무게 중심, 부피, 조각 사이 맞닿은 넓이, 묶음 계층을 구합니다. 결과는 `FractureAsset` 입니다.
 * @details 셀 i 는 모든 j 에 대해 "i 쪽 이등분 평면의 안쪽"의 교집합(볼록 다면체)이다.
 *          메시를 그 평면들로 차례로 자르면 조각 = 메시 ∩ 셀이 남는다. 가까운 시드부터 자르고, 조각이 평면에 닿지 않으면 건너뛰며, 남은 평면이 조각 반경보다 멀면 끝낸다.
 *          자른 곳마다 끊긴 고리를 이어 귀 자르기로 막는다(오목하거나 구멍 난 단면도 처리한다).
 *          같은 모서리를 나누는 두 삼각형이 같은 교점을 비트까지 같게 얻도록, 교점은 끝점을 정렬해서 구한다.
 *          그래서 캡 고리가 정확히 닫히고 조각은 다시 닫힌 메시가 된다.
 *          막은 면은 "j 쪽 평면에서 생겼다"를 기억해 두므로, 두 조각의 맞닿은 넓이를 구할 수 있다.
 *
 *          입력은 닫혀 있어야 한다. `AppearanceGeometry::isClosed` 는 같은 위치의 정점을 하나로 보고, 모든 모서리를 두 삼각형이 나누는지 검사한다.
 *          겹친 닫힌 부품 여럿도 입력으로 쓸 수 있다. 자르기 전에 허용 오차 안의 위치를 한 점으로 용접한다.
 *          조각은 위치가 비트까지 같은 정점끼리 닫혀 있다(`isClosedMesh`).
 *          세 평면이 만나는 셀 꼭짓점 둘레에는 아주 짧은 변이 남는다.
 *          시드와 난수는 `DestructionRandom` 이 만들므로, 같은 메시와 설정과 시드를 주면 어느 기계에서도 같은 조각이 나온다.
 *          에디터의 모델 임포트(`ModelImporter`)만 부르는 굽기 단계라 에디터에 둔다 — 런타임은 구운 `FractureAsset` 만 읽고, 2D 런타임 쪼개기와 함께 쓰는 설정은 `FractureSettings.h` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Asset/BakeStepList.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct FractureAsset;
    struct FractureSettings;
} // namespace sw

namespace sw::editor
{
    /** @brief 메시 쪼개기 함수 모음입니다. 전부 static 입니다. */
    REFLECT( DevReflect )
    struct SW_EDITOR_API MeshFractureUtil
    {
        REFLECT_BODY( DevReflect );
        /** @brief 쪼개기 결과를 바꾸는 수정마다 올리는 굽기 판입니다. 쪼개기 규칙이 있는 모델의 원본 해시에만 섞인다(`BakeStepList::mixVersions`, 형식 판과는 별개). */
        static constexpr uint32 kBakeVersion = 0;
        /**
         * @brief 메시(정점 · 인덱스)를 쪼갠 조각 에셋을 돌려줍니다. 범위 밖 번호는 오류입니다.
         * @details `_volume` 이 Mesh 가 아니면 대리 부피(경계 상자나 볼록 껍질)를 쪼개 안쪽 면, 껍질, 부피를 얻고,
         *          겉면은 원래 메시를 같은 평면으로 막지 않고 잘라 조각마다 붙인다. 열린 판자나 겹친 부품으로 된 모델(Kenney 상자)도 쪼갠다.
         * @param key 임포터의 굽기 단계 목록이 만든 키입니다(`BakeStepList::makeKey`). 판을 원본 해시에 섞는 목록 밖에서는 부를 수 없다.
         * @return 입력이 (Mesh 부피인데) 닫혀 있지 않거나 삼각형이 없거나 조각이 하나도 남지 않으면 그 이유입니다.
         */
        [[nodiscard]] static expected<FractureAsset> fracture( const BakeStepKey<MeshFractureUtil>& key, vector_reference<const MeshVertex> listMeshVertex, vector_reference<const uint32> listMeshIndex, const FractureSettings& fractureSettings );
        /** @brief 닫힌 삼각형 목록의 부피(감은 방향과 무관한 절댓값)와 무게 중심을 반환합니다. */
        static float32 computeVolume( vector_reference<const MeshVertex> listVertex, float3& outCentroid );
        /** @brief 정점들의 볼록 껍질(닫힌 삼각형 목록, 바깥이 반시계)을 반환합니다. 점이 한 평면에 있으면 비어 있습니다. */
        static void makeConvexHull( vector_reference<const MeshVertex> listVertex, vector<MeshVertex>& outListVertex );
        /** @brief 점이 닫힌 삼각형 목록 안에 있는지 반환합니다(감음 수, 구면각 합). */
        static bool isPointInside( vector_reference<const MeshVertex> listVertex, const float3& point );

    private:
        /** @brief 삼각형 목록이 닫혔는지 반환합니다. 위치가 비트까지 같은 점만 같은 정점으로 봅니다(쪼갠 조각이 정확히 닫혔는지 확인할 때 씁니다). */
        FUNCTION( TestCallable )
        static bool isClosedMesh( vector_reference<const MeshVertex> listVertex );
        /** @brief 허용 오차(1e-5) 안의 위치를 같은 정점으로 보고 닫혔는지 반환합니다. `AppearanceGeometry::isClosed` 를 쓰며, 임포트한 입력을 검사합니다. */
        FUNCTION( TestCallable )
        static bool isClosedWithinTolerance( vector_reference<const MeshVertex> listVertex );
    };
} // namespace sw::editor
