/**
 * @file AreaIndicatorComponent.h
 * @brief 범위 표시 — 원 · 부채꼴 · 직선(안쪽 반지름이 있으면 고리) 모양을 바닥에 따라 그리고, 차오른 뒤 같은 모양 안의 대상에 피해를 줍니다.
 * @details 판정과 그림이 한 값(`AreaShape`)을 쓴다 — 그려진 범위와 맞는 범위가 어긋나지 않는다(로스트아크 · 파이널판타지14 의 장판, 언리얼 GAS 타기팅 레티클 자리).
 *          모양은 오브젝트의 로컬 XZ 평면이고 앞이 +Z 다. 바닥 따라가기는 켤 때 격자 점마다 아래로 광선을 한 번 쏜다(차오르는 동안 다시 쏘지 않는다).
 *          바탕(옅게)과 차오름(진하게) 띠는 임시 오브젝트 둘의 동적 메시이고 색은 인스턴스 값이다. 피해는 고정 스텝으로 센 시간이 차면 한 번이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRaycastQuery;
    class Material;

    /** @brief 범위 모양의 종류입니다. */
    ENUM()
    enum class AreaShapeType : uint8
    {
        Circle = 0,
        Sector, ///< 앞(+Z)을 중심으로 양쪽 `_halfAngle` 도
        Line,   ///< 원점에서 앞으로 길이 `_radius`, 폭 `_width`
    };

    /** @brief 범위 하나의 모양 값입니다(로컬 XZ 평면, 앞 +Z). 판정(`contains`)과 그림(`computePoint`)이 같이 씁니다. */
    struct SW_GAME_API AreaShape
    {
        AreaShapeType _type{ AreaShapeType::Circle };
        float32       _radius{ 3.0f };                             ///< 원 · 부채꼴의 반지름, 직선의 길이
        float32       _innerRadius{ 0.0f };                        ///< 원 · 부채꼴의 뚫린 안쪽(고리)
        Radians       _halfAngle{ Radians::fromDegrees( 45.0f ) }; ///< 부채꼴의 반각
        float32       _width{ 1.0f };                              ///< 직선의 폭

        /** @brief 로컬 점 (@p x 오른쪽, @p z 앞)이 범위 안이면 true 입니다. */
        [[nodiscard]] bool contains( float32 x, float32 z ) const;
        /** @brief 평면의 점 @p point 가, 원점 @p origin 에서 단위 방향 @p forward 를 보는 범위 안이면 true 입니다. 오른쪽은 (forward.y, -forward.x) 입니다. */
        [[nodiscard]] bool containsAt( const float2& origin, const float2& forward, const float2& point ) const;
        /** @brief 격자 좌표의 로컬 점 (x, z) 입니다. @p u 는 가로 0..1, @p v 는 원점 쪽에서 바깥 0..1 입니다. */
        [[nodiscard]] float2 computePoint( float32 u, float32 v ) const;
    };

    /** @class AreaIndicatorComponent @brief 범위 표시와 그 판정입니다. 파일 머리말 참고. */
    REFLECT( Category = "Gimmick", DisplayName = "Area Indicator", Tooltip = "Draws a circle, sector or line on the ground, fills it, then damages tagged objects inside" )
    class SW_GAME_API AreaIndicatorComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AreaIndicatorComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        /** @brief 격자 칸 수입니다(가로 × 원점에서 바깥). */
        static constexpr uint32 kColumnCount       = 32;
        static constexpr uint32 kRowCount          = 8;
        static constexpr uint32 kPointCount        = ( kColumnCount + 1 ) * ( kRowCount + 1 );
        static constexpr uint32 kMaxGroundAttempts = 4;  ///< 바닥을 찾으며 겹쳐 선 대상을 건너뛰는 횟수
        static constexpr uint32 kVerticesPerCell   = 12; ///< 삼각형 둘, 양면
        static constexpr uint32 kVerticesPerRow    = kColumnCount * kVerticesPerCell;
        static constexpr uint32 kNotShown          = kRowCount + 1; ///< 아직 띠를 쓰지 않았다(`_shownFillRow`)

        explicit AreaIndicatorComponent( GameObject& owner );
        ~AreaIndicatorComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 지금 자리에서 차오르기를 시작합니다. 이미 차오르는 중이면 처음부터 다시 합니다. */
        FUNCTION( Category = "Area", CallInEditor )
        void activate();

        /**
         * @brief 피해 · 차오름 없이 @p shape 를 바닥에 보입니다(조준 미리보기). 틱 뒤 게임 스레드에서 부릅니다.
         * @details 모양이나 오브젝트 자리 · 방향이 바뀐 때만 바닥을 다시 찾습니다. 차오르는 중(`activate`)이면 아무것도 하지 않습니다.
         */
        void showPreview( GameObjectManager& manager, const AreaShape& shape );
        /** @brief 미리보기를 끕니다. */
        void hidePreview( GameObjectManager& manager );

    private:
        /** @brief 모양이 놓이는 자리와 오른쪽 · 위 · 앞 단위 축(월드)입니다. 주인의 배율은 빼므로 반지름 · 폭은 늘 m 입니다. 씬 컴포넌트가 없으면 false 입니다. */
        bool tryComputeShapeAxes( float3& outOrigin, float3& outRight, float3& outUp, float3& outAhead ) const;
        /** @brief 켠 자리의 격자 점(월드)을 구합니다.바닥을 아래로 광선으로 찾고, 없으면 오브젝트 높이를 씁니다. */
        void computeGroundPoints( const GameObjectManager& manager );
        /** @brief @p from 에서 @p to 로 쏘아 대상이 아닌 첫 바닥의 높이를 구합니다. */
        bool tryGetGround( const GameObjectManager& manager, const IRaycastQuery& query, const float3& from, const float3& to, float32& outHeight ) const;
        /** @brief 띠 메시를 쓰고, 다 찼으면 범위 안 대상에 피해를 줍니다(틱 뒤 게임 스레드). */
        void      applyProgress( GameObjectManager& manager );
        void      applyHits( GameObjectManager& manager );
        void      showLayer( GameObjectManager& manager, GameObjectHandle handle, uint32 rowCount, float32 alphaScale );
        void      stepOnce();
        AreaShape makeShape() const;
        /**
         * @brief 격자 점(`kPointCount` 개, 행 우선)으로 앞 @p rowCount 행을 삼각형 목록(양면, `kRowCount * kVerticesPerRow` 개)으로 만듭니다. 남는 행은 첫 점에 접습니다.
         */
        FUNCTION( TestCallable )
        static void rebuildVertices( const vector<float3>& listPoint, uint32 rowCount, vector<MeshVertex>& outListVertex );

    private:
        PROPERTY( Category = "Area", DisplayName = "Material", Required, Tooltip = "Translucent material that reads instance custom data 0 as its colour" )
        AssetRef<Material> _materialPath;
        PROPERTY( Category = "Area", DisplayName = "Radius", Min = 0.1, Tooltip = "Circle and sector radius, or line length", Units = m, Meta = "Shape=Circle, ShapeSelector=_shapeType, ShapeAxes=Ground" )
        float32 _radius{ 3.0f };
        PROPERTY( Category = "Area", DisplayName = "Inner Radius", Min = 0.0, Tooltip = "Hole of a ring", Units = m, Meta = "Shape=Circle, ShapeSelector=_shapeType, ShapeAxes=Ground" )
        float32 _innerRadius{ 0.0f };
        PROPERTY( Category = "Area", DisplayName = "Half Angle", Min = 1.0, Max = 180.0, Tooltip = "Sector half angle", Meta = "Shape=Sector, ShapeRange=_radius, ShapeSelector=_shapeType, ShapeAxes=Yaw" )
        Radians _halfAngle{ Radians::fromDegrees( 45.0f ) };
        PROPERTY( Category = "Area", DisplayName = "Width", Min = 0.1, Tooltip = "Line width", Units = m )
        float32 _width{ 1.0f };
        PROPERTY( Category = "Area", DisplayName = "Height", Min = 0.1, Tooltip = "Targets this far above or below the origin are hit, and the ground is searched this far", Units = m )
        float32 _height{ 2.0f };
        PROPERTY( Category = "Area", DisplayName = "Damage", Min = 0.0 )
        float32 _damage{ 20.0f };
        PROPERTY( Category = "Area", DisplayName = "Fill Time", Min = 0.0, Tooltip = "Time from activation to the hit", Units = s )
        Duration _fillTime{ Duration::fromMilliseconds( 1000 ) };
        PROPERTY( Category = "Area", DisplayName = "Damage Type", DefaultName )
        hashed_string _damageType{ "Area" };
        PROPERTY( Category = "Area", DisplayName = "Target Tags", Required, Tooltip = "Objects with all of these tags are hit" )
        TagContainer _targetTags{};
        PROPERTY( Category = "Area", DisplayName = "Hostile Color" )
        SRGBColor _hostileColor{ 1.0f, 0.25f, 0.15f, 0.7f };
        PROPERTY( Category = "Area", DisplayName = "Friendly Color" )
        SRGBColor _friendlyColor{ 0.2f, 0.6f, 1.0f, 0.7f };
        PROPERTY( Category = "Area", DisplayName = "Hostile", Tooltip = "Uses the hostile colour (a threat to the local player) instead of the friendly colour" )
        uint8 _bHostile : 1;
        PROPERTY( Category = "Area", DisplayName = "Activate On Begin Play" )
        uint8 _bActivateOnBeginPlay : 1;
        PROPERTY( RuntimeState, Category = "Area", DisplayName = "Playing", Tooltip = "Runtime: the area is filling and hits when full" )
        uint8                  _bPlaying : 1;
        [[maybe_unused]] uint8 _reserved : 5;
        PROPERTY( Category = "Area", DisplayName = "Shape" )
        AreaShapeType _shapeType{ AreaShapeType::Circle };

        PROPERTY( RuntimeState, Category = "Area", DisplayName = "Elapsed", Tooltip = "Runtime", Units = s )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState, Category = "Area", DisplayName = "Hit Count", Watch = "AreaIndicator.HitCount", Tooltip = "Runtime: objects hit so far" )
        uint32 _hitCount{ 0 };

        PROPERTY( NoSave )
        uint32 _shownFillRow{ kNotShown }; ///< 띠 메시에 마지막으로 쓴 차오름 행 수. 켜져 있지 않으면 `kNotShown`
        PROPERTY( NoSave )
        vector<float3> _listPoint;
        PROPERTY( NoSave )
        vector<MeshVertex> _listVertex; ///< 띠를 다시 짓는 작업 목록. 두 띠가 차례로 쓴다
        PROPERTY( NoSave )
        GameObjectHandle _baseObject;
        PROPERTY( NoSave )
        GameObjectHandle _fillObject;
        PROPERTY( NoSave )
        float3 _previewOrigin{}; ///< 미리보기 바닥 점을 찾은 때의 자리와 앞 점
        PROPERTY( NoSave )
        float3 _previewAhead{};
    };
} // namespace sw
