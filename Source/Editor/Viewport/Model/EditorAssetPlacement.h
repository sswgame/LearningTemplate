/**
 * @file EditorAssetPlacement.h
 * @brief 씬 뷰에 애셋을 놓을 자리(표면 피킹 · 격자 스냅)를 구합니다. ImGui 에 의존하지 않아 `Test/Unit/Editor/Viewport/Model` 가 화면 없이 본다.
 * @details 언리얼 뷰포트 배치(커서 아래 표면에 놓고 격자 스냅을 따른다)와 같은 자리다. 표면을 찾지 못하면 놓지 않는다 — 예전에는 원점에 놓았다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"
#include "Engine/World/Physics/IPhysicsSceneFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct Ray;

    class GameObjectManager;
} // namespace sw

namespace sw::editor
{
    struct EditorPlacementHit;

    /**
     * @class EditorAssetPlacement
     * @brief 표면 찾기와 스냅입니다. 상태가 없어 정적 함수 모음입니다.
     * @details 3D 는 정적 콜라이더 · 오브젝트 경계 중 가까운 것, 둘 다 없으면 앞쪽 바닥 평면이다. 카메라 뒤의 평면 교점은 버린다(화면에 보이지 않는 자리에 놓지 않는다).
     *          2D 는 Z = 0 평면 하나다(직교 카메라라 뒤 교점도 화면에 있다).
     */
    REFLECT( DevReflect )
    class EditorAssetPlacement
    {
    public:
        /** @brief 표면을 찾는 데 쓰는 입력입니다. 물리 사본이 없으면(2D · 물리 서비스 없음) 콜라이더 표면은 건너뛴다. */
        struct Query
        {
            const IPhysicsScene3D* _pPhysics{ nullptr };
            GameObjectManager*     _pManager{ nullptr };
            float32                _maxDistance{ 0.0f };                     ///< 이보다 먼 표면은 없는 것으로 본다(지평선 근처의 바닥 평면)
            float32                _snapStep{ 0.0f };                        ///< 0 보다 크면 바닥 두 축을 이 간격에 맞춘다(높이는 표면 그대로)
            ViewDimension          _viewDimension{ ViewDimension::Scene3D }; ///< 2D 는 Z = 0 평면만 본다(스프라이트는 평면에 놓인다)
        };

        REFLECT_BODY( DevReflect );
        /** @brief @p ray 아래의 놓을 자리를 찾습니다. 찾지 못하면 false 이고 @p outHit 의 표면은 `None` 입니다. */
        [[nodiscard]] static bool tryGetSurface( const Query& query, const Ray& ray, EditorPlacementHit& outHit );

    private:
        /** @brief 바닥 두 축(3D 는 X · Z, 2D 는 X · Y)을 @p step 간격에 맞춥니다. 높이 축은 그대로 둡니다. @p step 이 0 이하면 그대로입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static float3 snapToGrid( const float3& position, float32 step, ViewDimension dimension );
    };
} // namespace sw::editor
