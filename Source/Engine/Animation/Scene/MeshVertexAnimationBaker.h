/**
 * @file MeshVertexAnimationBaker.h
 * @brief 정점 애니메이션 표(`MeshVertexAnimation`) 베이크 — 스킨드 메시 + 스켈레톤 + 클립을 프레임 × 정점 표로 미리 스키닝합니다.
 * @details 표 형식은 Graphics(`MeshVertexAnimation`)가, 포즈 샘플은 Animation 이 맡습니다. 둘을 다 아는 애니메이션 씬 층(Animation/Scene)에 둡니다 —
 *          언리얼 AnimToTexture 가 애니메이션과 렌더 모듈을 함께 드는 플러그인인 것과 같은 자리입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    struct MeshVertexAnimation;

    class AnimationClip;
    class Mesh;
    class Skeleton;
} // namespace sw

namespace sw
{
    /**
     * @struct MeshVertexAnimationBaker
     * @brief 스킨드 메시 + 스켈레톤 + 클립을 표로 베이크합니다. 런타임이 처음 쓸 때 베이크하고(군중 시스템의 캐시), 같은 함수가 쿠킹의 자리입니다.
     * @details 프레임마다 클립을 샘플해(`AnimationClip::samplePose` — 애니메이터와 같은 길) 모델 공간 · 팔레트를 구하고, 정점을 mesh_skin.hlsl 과
     *          같은 식(가중치 넷의 선형 섞기, 노멀 정규화)으로 CPU 에서 스키닝합니다.
     */
    struct SW_API MeshVertexAnimationBaker
    {
        /**
         * @brief 한 표의 프레임 × 정점 수 상한입니다. 베이크는 위치 · 노멀을 float 로 다 모은 뒤 압축하므로 이 수 × 24 바이트를 잡는다(약 100 MB).
         * @details 15 fps 60 초 · 정점 10 만이면 9 천만으로 GB 를 넘는다. 먼 군중용 표라 이만큼이면 넉넉하다.
         */
        static constexpr uint64 kMaxSampleCount = uint64{ 4 } << 20;

        /**
         * @brief 베이크합니다. 메시에 스킨이 없거나 본 수가 스켈레톤과 다르거나, 관절 번호가 바인드 밖이거나, 프레임 × 정점이 `kMaxSampleCount` 를 넘으면 오류를 남기고 false 입니다.
         * @param framesPerSecond 표의 프레임율(먼 군중이라 낮게 — 15 정도).
         * @param bAnchorRootMotion 클립의 루트 모션 트랙을 시작 자리에 묶습니다(루트 모션을 오브젝트가 맡는 애니메이터와 같은 모양).
         */
        [[nodiscard]] static bool bake( const Mesh& skinMesh, const Skeleton& skeleton, const AnimationClip& clip, float32 framesPerSecond, bool bAnchorRootMotion,
                                        MeshVertexAnimation& outAnimation );
        /** @brief 팔레트로 메시 정점을 스키닝합니다(mesh_skin.hlsl 과 같은 식). 위치 · 노멀을 정점 순서로 냅니다. 관절 번호는 팔레트 안이어야 한다(`bake` 가 먼저 본다). */
        static void skinVertices( const Mesh& skinMesh, const vector<float4x4>& listPalette, vector<float3>& outListPosition, vector<float3>& outListNormal );
    };
} // namespace sw
