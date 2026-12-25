/**
 * @file CaptureFieldComponent.h
 * @brief 범위에 든 투사체 · 동적 강체를 붙잡아 궤도 곡선을 따라 돌리다가 놓는 힘장입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/BodyCaptureSource.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/CaptureSeat.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ProjectileCaptureSource.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Material;
    struct SurfaceKindCatalog;

    /**
     * @class CaptureFieldComponent
     * @brief 반지름 `_radius` 에 든 것을 `_capacity` 개까지 붙잡아, 소유자를 따라 움직이는 궤도(`_listPathPoint`, 소유자 로컬)를 돌립니다.
     * @details 시전자에 붙이면(자식 오브젝트) 궤도가 손 · 몸을 따라간다. 판정은 CPU 의 고정 스텝(60 Hz)이 정본이다. 붙잡은 탄은 포탑에서 빼 오고(걷지 않으니 유도도 멈춘다)
     *          놓을 때 편 · 유도 대상을 바꿔 이 힘장이 걷는다. 붙잡은 강체는 키네마틱이고 놓을 때 종류를 되돌리고 속도를 준다. 쥔 지 `_holdDuration` 이 지나면 하나씩 놓고,
     *          `_bBurstOnOverflow` 면 넘치는 하나가 들어올 때 모두 밖으로 터뜨린다. 파티클 · 군집은 `ICaptureSource` 를 더해 붙인다.
     *          `_distortionMaterialPath` 가 있으면 쥔 동안만 반지름 크기의 구를 왜곡 머티리얼로 그린다(오버워치 시그마 키네틱 그래스프처럼 잡는 동안만 보이는 장). 세기는 쥔 수에 비례한다.
     */
    REFLECT( TickMode = Main, Category = "Gimmick", DisplayName = "Capture Field", Tooltip = "Grabs projectiles and dynamic bodies, spins them on a path and throws them back" )
    class SW_GAME_API CaptureFieldComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CaptureFieldComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit CaptureFieldComponent( GameObject& owner );
        ~CaptureFieldComponent() override = default;

        void onBeginPlay() override;
        /** @brief 쥔 것을 모두 놓습니다. */
        void onEndPlay() override;
        /** @brief 꺼지면 쥔 것이 얼어붙지 않게 모두 놓습니다. */
        void onOwnerActiveInHierarchyChanged() override;
        void onTick( TickContext& context ) override;
        void onWorldOriginShifted( const float3& delta ) override;
        SW_DECLARE_STATE_IO_IN_PLACE();

        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 틱이 센 걸음만큼 `step` 합니다. 힘장끼리는 등록 순서로 돈다(겹친 힘장이 누가 잡는지가 워커 순서에 매이지 않는다). */
        void runPendingSteps( GameObjectManager& manager );
        /** @brief 고정 스텝 하나입니다(붙잡기 · 궤도 · 놓기 · 놓은 탄). 게임 스레드, 틱 밖. */
        void step( GameObjectManager& manager );
        /** @brief 쥔 것을 `_releaseMode` 로 모두 놓습니다. */
        FUNCTION( Category = "Capture", Exec )
        void releaseHeld();

        int32 getHeldCount() const { return _heldCount; }
        int32 getCaptureCount() const { return _captureCount; }
        int32 getReleaseCount() const { return _releaseCount; }
        int32 getOverflowCount() const { return _overflowCount; }
        int32 getHitCount() const { return _hitCount; }
        /** @brief 이펙트 · 천에 게시한 힘장 수입니다(쥔 것이 있으면 2, 없으면 0). */
        int32 getPublishedFieldCount() const { return _publishedFieldCount; }

    private:
        void stepOnce();
        /** @brief 붙잡을 종류를 번호로 고릅니다(`CaptureSeat::_sourceIndex`). */
        ICaptureSource& getSource( uint32 sourceIndex );
        /** @brief 쥔 것 하나를 @p mode 로 놓습니다. 목록에서 빼는 것은 부르는 쪽입니다. */
        void releaseSeat( GameObjectManager& manager, const CaptureSeat& seat, CaptureReleaseMode mode );
        void releaseAll( GameObjectManager& manager, CaptureReleaseMode mode );
        void captureNew( GameObjectManager& manager, const vector<float3>& listOrbit );
        void stepReleased( GameObjectManager& manager );
        /** @brief 쥔 것이 있으면 소용돌이 · 당김 힘장을 게시하고 없으면 거둡니다. 파티클 · 군집(`_fieldScale`)이 궤도를 따라 돕니다. */
        void publishForceField( GameObjectManager& manager );
        /** @brief 왜곡 구를 @p center 에 맞추고 세기를 쥔 수 비율로 둡니다. 쥔 것이 없으면 끕니다. */
        void updateDistortion( GameObjectManager& manager, const float3& center, bool bHasField );
        /** @brief 소유자 자리에서 가운데 · 앞 방향을 구합니다. 씬 컴포넌트가 없으면 false 입니다. */
        bool tryComputeFrame( float3& outCenter, float3& outAim ) const;

    private:
        static constexpr uint32 kProjectileSource = 0;
        static constexpr uint32 kBodySource       = 1;
        static constexpr uint32 kSourceCount      = 2;

        PROPERTY( Category = "Capture", DisplayName = "Radius", Min = 0.0, Units = m )
        float32 _radius{ 4.0f };
        PROPERTY( Category = "Capture", DisplayName = "Capacity", Min = 0 )
        int32 _capacity{ 4 };
        PROPERTY( Category = "Capture", DisplayName = "Hold Duration", Min = 0.0, Units = s, Tooltip = "Each held thing is released after this long, 0 = until releaseHeld" )
        Duration _holdDuration{ Duration::fromSeconds( 3 ) };
        PROPERTY( Category = "Capture", DisplayName = "Orbit Speed", Min = 0.0, Units = "m/s" )
        float32 _orbitSpeed{ 8.0f };
        PROPERTY( Category = "Capture", DisplayName = "Path Points", Tooltip = "Closed orbit curve around the anchor in the owner's local space", Units = m )
        vector<float3> _listPathPoint{};
        PROPERTY( Category = "Capture", DisplayName = "Anchor Offset", Units = m )
        float3 _anchorOffset{};
        PROPERTY( Category = "Capture", DisplayName = "Release Mode" )
        CaptureReleaseMode _releaseMode{ CaptureReleaseMode::Return };
        PROPERTY( Category = "Capture", DisplayName = "Release Speed", Min = 0.0, Units = "m/s" )
        float32 _releaseSpeed{ 20.0f };
        PROPERTY( Category = "Capture", DisplayName = "Release Homing Rate", Min = 0.0,
                  Tooltip = "Degrees per second a thrown back or aimed shot turns toward the target ahead of it, 0 = straight" )
        float32 _releaseHomingRate{ 0.0f };
        PROPERTY( Category = "Capture", DisplayName = "Burst On Overflow", Tooltip = "One more than the capacity throws everything outward" )
        uint8 _bBurstOnOverflow : 1;
        PROPERTY( Category = "Capture", DisplayName = "Excluded Shot Tags", Tooltip = "Shots of turrets with any of these tags cannot be grabbed" )
        TagContainer _excludedShotTags{};
        PROPERTY( Category = "Capture", DisplayName = "Released Shot Tags", Tooltip = "Surface reaction rows select the released shots by these tags" )
        TagContainer _releasedShotTags{};
        PROPERTY( Category = "Capture", DisplayName = "Body Tags", Tooltip = "Dynamic rigid bodies with these tags can be grabbed" )
        TagContainer _bodyTags{};
        PROPERTY( Category = "Capture", DisplayName = "Target Tags", Tooltip = "Objects the released shots can hit" )
        TagContainer _targetTags{};
        PROPERTY( Category = "Capture", DisplayName = "Hit Radius", Min = 0.01, Units = m )
        float32 _hitRadius{ 0.6f };
        PROPERTY( Category = "Capture", DisplayName = "Team", Tooltip = "Team of the released shots" )
        int32 _team{ 0 };
        PROPERTY( Category = "Distortion", DisplayName = "Distortion Material", Tooltip = "Distortion material on a sphere of the field radius while something is held, empty draws nothing" )
        AssetRef<Material> _distortionMaterialPath;
        PROPERTY( Category = "Distortion", DisplayName = "Distortion Strength", Min = 0.0, Max = 0.2, Tooltip = "Screen UV offset when the field holds its full capacity" )
        float32 _distortionStrength{ 0.06f };

        PROPERTY( RuntimeState, Category = "Capture", DisplayName = "Held Count", Tooltip = "Runtime" )
        int32 _heldCount{ 0 };
        PROPERTY( RuntimeState, Category = "Capture", DisplayName = "Capture Count", Tooltip = "Runtime" )
        int32 _captureCount{ 0 };
        PROPERTY( RuntimeState, Category = "Capture", DisplayName = "Release Count", Tooltip = "Runtime" )
        int32 _releaseCount{ 0 };
        PROPERTY( RuntimeState, Category = "Capture", DisplayName = "Overflow Count", Tooltip = "Runtime" )
        int32 _overflowCount{ 0 };
        PROPERTY( RuntimeState, Category = "Capture", DisplayName = "Hit Count", Tooltip = "Runtime" )
        int32 _hitCount{ 0 };
        PROPERTY( RuntimeState, Category = "Capture", DisplayName = "Published Field Count", Tooltip = "Runtime" )
        int32 _publishedFieldCount{ 0 };
        PROPERTY( RuntimeState, Category = "Distortion", DisplayName = "Distortion Intensity", Tooltip = "Runtime" )
        float32 _distortionIntensity{ 0.0f }; ///< 지금 왜곡 세기(0 = 꺼짐)
        PROPERTY( Transient )
        GameObjectHandle _distortionObject{}; ///< 왜곡 구(시작할 때 꺼 둔 채 만든다)

        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 }; ///< 틱이 세고 `runPendingSteps` 가 걷는 걸음 수
        PROPERTY( CustomState )
        vector<CaptureSeat> _listSeat{}; ///< 쥔 것
        PROPERTY( CustomState )
        ProjectileCaptureSource _projectileSource{};
        PROPERTY( CustomState )
        BodyCaptureSource _bodySource{};
        PROPERTY( Transient )
        SharedAssetRef<SurfaceKindCatalog> _surfaceTableRef{};
        PROPERTY( Transient )
        vector<CapturedObject> _listTakenScratch{};
        PROPERTY( Transient )
        vector<float3> _listOrbitScratch{};
        PROPERTY( Transient )
        vector<GameObject*> _listTagged{};
        PROPERTY( Transient )
        vector<TurretShotTarget> _listShotTarget{};
    };
} // namespace sw
