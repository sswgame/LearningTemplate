/**
 * @file EditorViewportRayPick.h
 * @brief 뷰포트 클릭 피킹을 담당합니다. 레이와 처음 만나는 오브젝트와 컴포넌트를 찾으며, ImGui 에 의존하지 않습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Graphics/View/SceneViewQuery.h"

namespace sw
{
    struct Ray;
    struct float4x4;

    class Component;
    class GameObject;
    class GameObjectManager;
} // namespace sw

namespace sw::editor
{
    /** @brief 피킹 결과입니다. 맞은 것이 없으면 포인터가 nullptr 입니다. */
    struct EditorPickResult
    {
        GameObject* _pObject{ nullptr };
        Component*  _pComponent{ nullptr };
        float32     _distance{ 0.0f }; ///< 레이 원점에서의 거리
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorViewportRayPick
     * @brief 뷰포트 피킹 로직입니다. 경계는 컴포넌트가 선언하고(`SceneComponent::getWorldBounds`), 같은 거리에서 어느 종류가 이기는지는 이 클래스 안의 테이블이 정합니다.
     * @details 경계 구는 거르기만 하고 답은 더 좁은 모양이 낸다 — 메시는 메시 공간 상자(OBB) 뒤에 화면과 같은 자세(스킨 · 모프 · VAT)의 삼각형,
     *          그 밖은 선언한 월드 상자다(Godot 4 의 에디터 피킹 · 언리얼 스켈레탈 메시 라인 트레이스와 같은 단계). 경계가 없는 SceneComponent(빈 트랜스폼 · 빛 ·
     *          게임이 만든 컴포넌트)는 기본 반지름으로 검사한다. 주 컴포넌트(`getPrimarySceneComponent()`)만 보면 게임이 만든 컴포넌트를 클릭으로 집을 수 없다.
     *          ImGui 를 쓰지 않으므로 단위 테스트(`Test/Unit/`) 가 실제 씬으로 검증한다.
     */
    class EditorViewportRayPick
    {
    public:
        /** @brief 기본 반지름입니다. 경계를 선언하지 않은 컴포넌트만 이 크기로 집습니다(선언한 컴포넌트에 쓰면 피벗 둘레 빈 곳이 집힌다). */
        static constexpr float32 kFallbackRadius = 0.35f;

        /**
         * @brief 레이와 가장 먼저 만나는 오브젝트와 컴포넌트를 찾습니다.
         * @param dimension `Flat2D` 이면 같은 거리에서 스프라이트와 콜라이더가 메시보다 우선합니다.
         * @return 맞은 것이 있으면 true 이고 outResult 를 채웁니다.
         */
        static bool pick( GameObjectManager* pManager, const Ray& ray, ViewDimension dimension, EditorPickResult& outResult );

        /** @brief 레이와 구의 교차를 검사합니다. 맞으면 outHitT 에 원점으로부터의 거리(0 이상)를 씁니다. */
        static bool rayHitsSphere( const float3& origin, const float3& dir, const float3& center, float32 radius,
                                   float32& outHitT );

        /**
         * @brief 캔버스 정규 좌표(u, v ∈ [0,1], 왼쪽 위가 0, 0)에서 월드 레이를 만듭니다.
         * @details 근평면(NDC z 0)과 원평면(z 1)을 역투영해 잇는다. 원점은 근평면 위의 점이고, 방향은 단위 벡터다.
         *          피킹, 자, 애셋 드롭이 같은 레이를 쓴다.
         * @return 역행렬이 퇴화했으면 false 입니다.
         */
        static bool makeRay( const float4x4& invViewProj, float32 u, float32 v, Ray& outRay );

        /**
         * @brief 레이와 축 평면(axisIndex 0, 1, 2 는 각각 X, Y, Z = 0)의 교점을 구합니다. 평행하면 false 입니다.
         * @details 자는 바닥(Y = 0)을 쓰고, 애셋 드롭은 2D 에서 Z = 0, 3D 에서 Y = 0 을 쓴다. 평면이 레이 뒤에 있어도 교점을
         *          구한다. 카메라가 바닥 아래에 있을 때 드롭이 원점으로 튀지 않게 하기 위해서다. 교점의 축 성분은 정확히 0 이다.
         */
        static bool rayHitsAxisPlane( const Ray& ray, uint32 axisIndex, float3& outPoint );
        /** @brief 보기 차원 @p dimension 의 바닥 축입니다 — 2D 는 Z(XY 평면), 3D 는 Y(XZ 평면)다. 자 · 애셋 드롭 · 맥락 메뉴 자리가 같은 바닥을 쓴다. */
        static uint32 getGroundAxis( ViewDimension dimension ) { return dimension == ViewDimension::Flat2D ? 2u : 1u; }
        /** @brief 레이와 보기 차원 @p dimension 의 바닥(`getGroundAxis` 축 = 0)의 교점입니다(`rayHitsAxisPlane`). */
        static bool rayHitsGround( const Ray& ray, ViewDimension dimension, float3& outPoint ) { return rayHitsAxisPlane( ray, getGroundAxis( dimension ), outPoint ); }
    };
} // namespace sw::editor
