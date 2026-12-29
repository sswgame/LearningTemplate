/**
 * @file ShooterXrayComponent.h
 * @brief 킬캠이 명중에서 멈춘 동안 맞은 몸을 뼈대로 보이는 X선 연출입니다(스나이퍼 엘리트의 X선 킬캠). 잔혹 표현을 끄면(`gv_gore`) 하지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    struct KillcamHit;

    /** @brief 맞은 부위(히트 존) 하나에 겹쳐 보이는 장기입니다. */
    REFLECT()
    struct ShooterXrayOrgan
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Hit zone of the physics asset" )
        hashed_string _zone{};
        PROPERTY( Min = 0.01, Units = m, Tooltip = "Radius of the organ drawn at the hit" )
        float32 _radius{ 0.1f };
        PROPERTY( Tooltip = "Colour of the organ (linear HDR)" )
        float4 _color{ 6.0f, 0.4f, 0.4f, 1.0f };
    };

    /**
     * @class ShooterXrayComponent
     * @brief 킬캠 오브젝트에 함께 붙어, 멈춤 구간마다 맞은 몸의 메시를 숨기고 기록한 뼈대(`KillcamHit::_boneSegments`)와 장기를 그립니다.
     * @details 판정 결과를 다시 셈하지 않는다 — 뼈대는 쓰러뜨린 순간에 기록한 값이고, 탄이 지난 길 가까운 뼈가 부서진 색이다.
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter X-Ray", Tooltip = "Skeleton and organ view while the killcam holds on a hit" )
    class ShooterXrayComponent : public GameComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ShooterXrayComponent );

        explicit ShooterXrayComponent( GameObject& owner );
        ~ShooterXrayComponent() override = default;

        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        FUNCTION( Watch = "Shooter.XrayBoneCount", Tooltip = "Bones the X-ray view shows now (0 when it is not shown)" )
        int32 getBoneCount() const { return _boneCount; }
        FUNCTION( Watch = "Shooter.XrayBrokenCount", Tooltip = "Bones the bullet broke in the X-ray view shown now" )
        int32 getBrokenCount() const { return _brokenCount; }

    private:
        friend struct ShooterXrayComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 멈춘 명중을 다시 맞춥니다(틱 뒤) — 앞 연출을 걷고 새 명중을 그립니다. */
        void flushView();
        void show( GameObjectManager& manager, const KillcamHit& hit, const float3& direction, Duration lifetime );
        /** @brief 숨긴 몸을 다시 보입니다. */
        void hide( GameObjectManager& manager );

        /** @brief 탄이 지난 길(@p entry → @p exit)에서 @p radius 안의 뼈(두 점 @p from · @p to)가 부서진 것으로 보이는지입니다. */
        [[nodiscard]] static bool isBroken( const float3& entry, const float3& exit, const float3& from, const float3& to, float32 radius )
        {
            return float3::getDistanceSquaredBetweenSegments( entry, exit, from, to ) <= radius * radius;
        }

    private:
        PROPERTY( Category = "X-Ray", DisplayName = "Bone Colour", Tooltip = "Linear HDR colour of the bones" )
        float4 _boneColor{ 2.5f, 2.8f, 3.0f, 1.0f };
        PROPERTY( Category = "X-Ray", DisplayName = "Broken Colour", Tooltip = "Linear HDR colour of the bones the bullet broke" )
        float4 _brokenColor{ 8.0f, 1.0f, 0.2f, 1.0f };
        PROPERTY( Category = "X-Ray", DisplayName = "Bone Width", Min = 0.001, Units = m, Tooltip = "Thickness of a drawn bone" )
        float32 _boneWidth{ 0.03f };
        PROPERTY( Category = "X-Ray", DisplayName = "Break Radius", Min = 0.0, Units = m, Tooltip = "Bones this close to the bullet path are shown broken" )
        float32 _breakRadius{ 0.25f };
        PROPERTY( Category = "X-Ray", DisplayName = "Break Depth", Min = 0.0, Units = m, Tooltip = "How far past the entry point the bullet path breaks bones" )
        float32 _breakDepth{ 1.5f }; ///< 맞은 자리는 히트박스 겉면이다. 큰 몸(QuadShell 몸 상자 0.9 ~ 1.3 m)의 뼈는 안쪽에 있다
        PROPERTY( Category = "X-Ray", DisplayName = "Organs", Tooltip = "Organ drawn at a hit in a zone (zones without one show bones only)" )
        vector<ShooterXrayOrgan> _organs{};

        // 아래는 연출 상태라 `RuntimeState` 가 아니다 — 킬캠 연출은 리플레이에 실리지 않는 명령 · 사용자 설정(`gv_gore`)을 따라 달라져, 해시에 접으면 재생이 갈린다.
        PROPERTY( Transient )
        GameObjectHandle _hiddenBody{};
        /** @brief 보일 명중이 없다는 `_wantedHit` 값입니다. */
        static constexpr int32 kNoHit = -1;

        PROPERTY( Transient )
        int32 _wantedHit{ kNoHit }; ///< 보여야 하는 명중 번호
        PROPERTY( Transient )
        int32 _boneCount{ 0 };
        PROPERTY( Transient )
        int32 _brokenCount{ 0 };
    };
} // namespace sw
