/**
 * @file BodySurfacePick.h
 * @brief 캐릭터(몸과 부품 오브젝트)의 표면을 광선으로 집습니다 — 맞은 메시 구간과 그 자리의 UV. 캐릭터 편집 창의 몸 탭(구간 고르기 · 문신 배치)과 피격 칠하기(탄 · 근접 → 상처 · 피 · 찢김)가 쓴다.
 * @details 표면 하나(`BodySurfacePick`)는 오브젝트 하나의 메시를 지금 포즈로 월드에 옮긴 정점이다 — 먼저 모프 타깃 가중치(얼굴 표정 · 커브)만큼 레스트에 차이를 더하고
 *          (스키닝 컴퓨트와 같은 차례), 스킨 정점이면 그 유닛의 스킨 팔레트(GPU 스키닝과 같은 행렬)로 CPU 스키닝하고(`MeshSkinBinding::skinVertex`), 아니면 월드로만 옮긴다. 삼각형마다 광선과 맞추고(`Ray::intersectTriangle`, 양면)
 *          모든 표면 중 가장 가까운 맞음이 답이다. 언리얼의 스켈레탈 메시 라인 트레이스(스키닝된 정점 · 피직스 에셋) · 섹션 클릭 선택 · 데칼 배치와 같은 자리다.
 *          ImGui 와 씬을 모릅니다 — 표면은 부르는 쪽이 오브젝트에서 모아 짓는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Mesh;
    struct MeshMorphTarget;
    struct MeshSection;
    struct MeshSkinVertex;
    struct MeshVertex;

    /**
     * @brief 집을 표면 하나입니다 — 오브젝트 하나의 메시를 지금 포즈로 월드에 옮긴 정점과, 메시의 인덱스 · UV · 구간을 보는 칸입니다.
     * @details 보는 칸은 메시가 가진 목록이다. `refresh` 로 지은 표면은 메시 내용 토큰 · 월드 · 팔레트 · 모프 가중치 · 정점 마스크가 그대로면 다시 스키닝하지 않고 두고 쓴다.
     *          CPU 정점을 놓은 메시에서 `Keep` 으로 다시 읽은 메시는 `_pKeptMesh` 가 쥐어, 보는 칸이 표면보다 먼저 사라지지 않는다.
     */
    REFLECT( DevReflect )
    struct SW_API BodySurfacePick
    {
        REFLECT_BODY( DevReflect );
        vector<float3>                      _listPosition{}; ///< 정점마다 지금 포즈의 월드 자리(`_listVertex` 와 같은 순서)
        vector_reference<const MeshVertex>  _listVertex{};   ///< 메시 정점(UV 를 읽는다)
        vector_reference<const uint32>      _listIndex{};
        vector_reference<const MeshSection> _listSection{};
        uint8                               _bSkin{ SW_FALSE }; ///< 피부(몸) 표면이다 — 문신 · 피부 층의 UV 가 이 표면의 것이다
        shared_ptr<const Mesh>              _pKeptMesh{};       ///< 보는 칸의 주인 — 그리기용으로 읽은 메시 대신 `Keep` 으로 읽은 메시를 쓸 때만 든다(메시 캐시는 약한 참조다)

        // `refresh` 가 기억하는 지은 때의 입력
        IdentityToken    _builtContentID{};
        float4x4         _builtWorld{};
        vector<float4x4> _listBuiltPalette{};
        vector<float32>  _listBuiltMorphWeight{};
        vector<uint8>    _listBuiltVertexMask{};

        /**
         * @brief @p mesh 를 지금 포즈로 월드에 옮긴 표면으로 갱신합니다(`build` + 인덱스 · 구간 칸, @p listVertexMask 는 `build` 의 것). 지난 갱신과 입력이 같으면 아무것도 하지 않습니다.
         * @details 스키닝은 정점 수에 비례하는 CPU 일이라, 자세가 멈춘 프레임(윤곽을 켠 채 가만히 있는 대부분의 프레임)에서 건너뛴다. 팔레트 · 가중치 · 마스크는 값으로 견준다(세대 번호가 없다 — 값 비교가 정점 수만큼의 스키닝보다 싸다).
         */
        void refresh( const Mesh& mesh, const vector<float32>& listMorphWeight, const vector<float4x4>& listPalette, const float4x4& world,
                      const vector<uint8>& listVertexMask = {} );

    private:
        /**
         * @brief 메시 정점 @p listVertex 를 지금 포즈로 월드에 옮겨 표면을 짓습니다.
         * @param listMorphTarget 메시의 모프 타깃입니다(`Mesh::getMorphTargets`).
         * @param listMorphWeight 타깃 순서의 가중치입니다(`SkeletalMeshComponent::getMorphWeights`). 수가 타깃 수와 다르면(유닛이 없거나 다른 메시의 가중치) 모프를 넣지 않는다.
         * @param listSkin 정점마다 본 영향입니다. 비었거나 @p listPalette 가 비면 스키닝하지 않는다(단단한 부품).
         * @param listPalette 유닛의 스킨 팔레트입니다(`SkeletalMeshComponent::computeSkinPalette` — 역 바인드 × 모델 공간).
         * @param world 오브젝트의 월드 행렬입니다(스킨 결과는 유닛 모델 공간이다).
         * @param listVertexMask 비면 모든 정점을, 아니면 0 이 아닌 정점만 월드로 옮깁니다(나머지 `_listPosition` 은 쓰지 않는다).
         */
        FUNCTION( TestCallable )
        static void build( vector_reference<const MeshVertex> listVertex, vector_reference<const MeshMorphTarget> listMorphTarget, vector_reference<const float32> listMorphWeight,
                           vector_reference<const MeshSkinVertex> listSkin, const vector<float4x4>& listPalette, const float4x4& world, BodySurfacePick& outSurface,
                           vector_reference<const uint8> listVertexMask = {} );
    };

    /** @brief 표면 집기의 결과입니다. */
    REFLECT( DevReflect )
    struct SW_API BodySurfaceHit
    {
        REFLECT_BODY( DevReflect );
        float3           _position{};       ///< 맞은 월드 자리
        float2           _uv{};             ///< 맞은 자리의 UV(무게중심 보간)
        float32          _distance{ 0.0f }; ///< 광선 시작에서의 거리
        uint32           _surface{ 0 };     ///< 맞은 표면 번호(`pick` 이 참일 때만 읽는다)
        optional<uint32> _section;          ///< 맞은 삼각형이 든 구간 번호. 구간이 없으면 비어 있다.
        uint32           _triangle{ 0 };    ///< 맞은 삼각형 번호(`pick` 이 참일 때만 읽는다)

        /** @brief 광선(@p origin, 단위 방향 @p direction)이 표면들과 처음 맞는 자리를 찾습니다. 맞지 않으면 false 입니다. */
        [[nodiscard]] static bool pick( vector_reference<const BodySurfacePick> listSurface, const float3& origin, const float3& direction, BodySurfaceHit& outHit );

    private:
        /** @brief 삼각형 @p triangle(인덱스 칸 triangle × 3)이 든 구간 번호입니다. 없으면 비어 있습니다. */
        FUNCTION( TestCallable )
        static optional<uint32> findSection( vector_reference<const MeshSection> listSection, uint32 triangle );
    };
} // namespace sw
