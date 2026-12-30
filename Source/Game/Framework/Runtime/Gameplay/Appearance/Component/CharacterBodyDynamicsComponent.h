/**
 * @file CharacterBodyDynamicsComponent.h
 * @brief 캐릭터 몸 동작입니다. 외형이 고른 몸 프로필(`*.bodyprofiles.xml`)을 실행 중인 몸에 겁니다 — 굽 높이(발 디딤 IK 입력), 지글(물성 · 동작 배율 · 맞음 충격), 주름 매핑,
 *        눈동자 순응(눈에 닿는 실제 빛), 체액(눈물 · 침 자국과 화장 번짐).
 * @details 같은 오브젝트의 `CharacterAppearanceComponent`(해석 결과 · 표면 상태 · 발 들림), `PoseModifierComponent`(리그 몸 입력), `FacialAnimationComponent`(주름),
 *          `SkeletalAnimatorComponent`(동공 감정 · 체액 방아쇠 커브)를 읽고 쓴다. 해석이 바뀌면(해시) 프로필을 다시 건다.
 *          - 빛: 장면의 방향광(시간대 · 날씨가 `DaylightComponent` 로 세기를 정한다)이 눈에서 해 쪽으로 쏜 광선에 막히지 않으면 세기만큼, 막히면(실내 · 그늘) 방향광의 주변광만큼,
 *            점광은 거리 제곱으로 준다. 렌더러의 노출 측정을 GPU 에서 읽어 오지 않는다 — 게임 스레드가 프레임마다 쓰는 값이 같은 원천(해 세기 · 주변광)이라 늦지 않는다.
 *          - 물리 질의 · 표면 쓰기는 틱 뒤 게임 스레드에서 한다(`CharacterWetnessComponent` 와 같은 길).
 *          언리얼에서는 캐릭터 블루프린트 · 애님 BP · 머티리얼 파라미터 콜렉션이 나눠 하는 일을, 데이터 프로필 하나와 이 컴포넌트로 모았다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/RateAccumulator.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/SkinLayerCatalog.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AnimationNotifyInfo;
    struct HitInfo;
    class CharacterAppearanceComponent;
    class GameObjectManager;
    class VFXComponent;
    struct CharacterBodyProfileDef;
    struct BodyFluidDef;

    /** @class CharacterBodyDynamicsComponent @brief 파일 머리말 참고. 외형 컴포넌트와 같은 오브젝트에 둡니다. */
    REFLECT( Category = "Character", DisplayName = "Character Body Dynamics", Tooltip = "Applies the appearance body profile: heel foot lift, jiggle, wrinkles, pupil adaptation, tears and smearing" )
    class SW_GAME_API CharacterBodyDynamicsComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CharacterBodyDynamicsComponent );

        explicit CharacterBodyDynamicsComponent( GameObject& owner );
        ~CharacterBodyDynamicsComponent() override = default;

        void onTick( TickContext& context ) override;
        /** @brief 피부 층 번짐과 그것이 선 외형 해석의 해시입니다. 같은 해석을 적용한 뒤(`applyProfile`)에 되돌린다. */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );
        SW_DEFERRED_STATE_RESTORE( _restore );

        /** @brief 지글 충격(월드 속도 m/s)을 더합니다(착지 · 게임 코드). 다음 리그 준비 단계에 들어간다. */
        FUNCTION( Category = "Dynamics", DevCommand )
        void addImpulse( const float3& worldVelocity );
        /** @brief 체액 방아쇠를 @p seconds 동안 @p strength 로 켭니다(편집 창 미리보기의 울기 · 침 단추, 시나리오). 애니메이터 커브와 큰 쪽을 쓰고 0..1 로 자른다(`computeTriggerStrength`). */
        FUNCTION( Category = "Dynamics", DevCommand )
        void triggerFluid( const hashed_string& trigger, float32 seconds, float32 strength );
        /**
         * @brief 이 오브젝트의 발에서 @p height 위, 진행 방향의 오른쪽으로 @p side 를 @p yawDegrees 방향(0 = +Z)으로 지나는 맞음 하나를 실제 배달 길(`CharacterHitResult::deliverHit`)로 보냅니다. 시나리오 · 편집 확인용입니다.
         */
        [[nodiscard]] FUNCTION( DevCommand = "surface.hit", Tooltip = "Deliver a test hit at a height, travelling along a yaw, so it paints wound, blood and clothing tear" )
        bool deliverTestHit( float32 height, float32 yawDegrees, float32 side );
        /** @brief 씻기 — 화장 번짐을 지운다(체액 자국은 표면 채널의 마르기가 지운다). */
        void clearSmears();
        /** @brief 쌓인 게임 초만큼 몸 동작을 진행합니다(`CharacterBodyDynamicsSystem` 이 틱 뒤 게임 스레드에서 부른다). */
        void update( GameObjectManager& manager );

        float32 getFootLift() const { return _footLift; }
        float32 getPupilSize() const { return _pupilSize; }
        float32 getEyeLuminance() const { return _eyeLuminance; }
        /** @brief 지글 노드 끝 입자가 애니메이션 자세에서 벗어난 가장 큰 거리(m)입니다(감시 값). */
        FUNCTION( Watch = "Body.JiggleDisplacement", Tooltip = "Largest distance (m) a jiggle tip is away from its animated pose" )
        float32 computeJiggleDisplacement() const;
        /** @brief 체액 채널 마스크의 가장 큰 값입니다(감시 값 — 울면 오르고 마르면 내린다). */
        FUNCTION( Watch = "Body.FluidWetness", Tooltip = "Largest tear / saliva mask value on the target" )
        float32 computeFluidWetness() const;
        /** @brief 피부 층 번짐의 가장 큰 묽음(0..1)입니다(감시 값 — 눈물 길 아래 마스카라가 묽어진다). */
        FUNCTION( Watch = "Body.SmearDilution", Tooltip = "Largest makeup smear dilution (0..1) on the target" )
        float32 computeMaxSmearDilution() const;
        /** @brief 지금 방울 · 가닥을 내는 체액 효과 수입니다(감시 값 — 눈물이 턱에 닿으면 방울, 침 방아쇠가 켜진 동안 가닥). */
        FUNCTION( Watch = "Body.FluidEffects", Tooltip = "Tear drip / saliva strand effects emitting on the target" )
        float32 computeActiveFluidEffects() const;
        /** @brief 해석 순서의 피부 층 번짐 상태입니다(굽기가 읽는다). */
        const vector<SkinLayerSmearState>& getSmearStates() const { return _listSmear; }

    protected:
        /** @brief 맞음 · 애니메이션 알림 사건을 구독하고, 몸 동작 프레임 시스템(`CharacterBodyDynamicsSystem`)을 붙입니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 마지막 컴포넌트면 프레임 시스템을 뗍니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 체액 방출 하나의 실행 상태입니다. */
        struct FluidStream
        {
            vector<float32>                _listDistance{}; ///< 흐르는 줄기마다 경로 위 거리(UV)
            hashed_string                  _name{};
            TComponentHandle<VFXComponent> _effect{};              ///< 방울 · 가닥 효과(이 오브젝트에 붙인 것 — 처음 켤 때 만든다)
            RateAccumulator                _emitAccumulator{};     ///< 새 줄기까지 쌓인 몫
            Countdown                      _dripRemaining{};       ///< 방울이 더 떨어질 시간
            uint8                          _bEffectOn{ SW_FALSE }; ///< 효과의 방출기를 켜 두었다
        };

        /** @brief 수동 방아쇠 하나입니다(`triggerFluid`). */
        struct ManualTrigger
        {
            hashed_string _trigger{};
            Countdown     _remaining{}; ///< 켜져 있을 남은 플레이 시간
            float32       _strength{ 0.0f };
        };

        /** @brief 표면에 아직 찍지 않은 맞음 하나입니다. */
        struct PendingHit
        {
            float3 _point{};
            float3 _direction{}; ///< 단위
        };

        /** @brief 맞음(`GameObjectEvents::_hitReceived`)이 지글에 충격을 주고(때린 방향 × 충격량 × `_hitImpulseScale`), 피해가 있으면 표면에 찍을 줄에 넣습니다. */
        void handleHit( const HitInfo& hit );
        /** @brief 쌓인 맞음을 지금 포즈의 표면에 찍습니다 — 살에 상처 · 피, 옷에 피와 (켰으면) 찢김. */
        void paintHits( CharacterAppearanceComponent& appearance );
        /** @brief 홍조(`_flushChannel`)를 감정 커브 · 게임 태그 · 운동(빠른 이동) · 추위(`_snowChannel` 에 쌓인 눈) 가운데 가장 큰 것으로 서서히 옮깁니다. */
        void updateFlush( CharacterAppearanceComponent& appearance, float32 seconds );
        /** @brief 알림 이벤트 `_wipeEvent`(손으로 닦기, `GameObjectEvents::_animationNotify`)가 화장 층을 아래로 끕니다. */
        void handleAnimationNotify( const AnimationNotifyInfo& notify );
        /** @brief 해석이 바뀌었으면 프로필(지글 물성 · 주름 · 번짐 칸 수)을 다시 겁니다. */
        void applyProfile( CharacterAppearanceComponent& appearance, const CharacterBodyProfileDef* pProfile, uint64 resolvedHash );
        /** @brief 눈 위치의 빛 세기를 잽니다(방향광 + 가림 광선 + 점광). */
        float32 measureEyeLuminance( GameObjectManager& manager, const float3& eye ) const;
        /** @brief 동공 크기를 순응시켜 몸 머티리얼에 겁니다. */
        void updatePupil( GameObjectManager& manager, CharacterAppearanceComponent& appearance, const CharacterBodyProfileDef& profile, float32 seconds );
        /** @brief 체액 줄기를 내고 흘려 표면 채널과 화장 번짐에 찍습니다. */
        void updateFluids( CharacterAppearanceComponent& appearance, const CharacterBodyProfileDef& profile, float32 seconds );
        /**
         * @brief 체액 효과(방울 · 가닥)를 켜고 끄고 소켓에 둡니다. 효과 컴포넌트는 처음 켤 때 이 오브젝트에 붙인다(꺼도 남아 떨어지던 방울은 끝까지 떨어진다).
         * @param amount 이번 방아쇠 세기입니다(가닥). @param arrivedCount 이번에 경로 끝(턱)에 닿은 줄기 수입니다(방울).
         */
        void updateFluidEffect( CharacterAppearanceComponent& appearance, const BodyFluidDef& def, FluidStream& stream, float32 amount, uint32 arrivedCount, float32 seconds );
        /** @brief 붙인 체액 효과를 모두 뗍니다(프로필이 바뀌었다). */
        void removeFluidEffects();
        /** @brief 방아쇠 @p trigger 의 이번 세기입니다(애니메이터 커브와 수동 방아쇠 중 큰 쪽). */
        float32 computeTriggerStrength( const hashed_string& trigger ) const;

    private:
        PROPERTY( DefaultName, Category = "Eyes", DisplayName = "Eye Socket", Tooltip = "Socket whose world position is where the eye light is measured" )
        hashed_string _eyeSocket{ "Eyes" };
        PROPERTY( Category = "Jiggle", DisplayName = "Hit Impulse Scale", Min = 0.0, Tooltip = "Jiggle velocity (m/s) per newton-second of hit impulse" )
        float32 _hitImpulseScale{ 0.02f };
        PROPERTY( Category = "Eyes", DisplayName = "Sun Trace Distance", Min = 0.0, Units = m, Tooltip = "Ray length from the eye towards the sun; a hit means shade or an interior" )
        float32 _sunTraceDistance{ 50.0f };
        PROPERTY( Required, Category = "Smear", DisplayName = "Wipe Event", Tooltip = "Animation notify event that wipes the face (drags makeup sideways)" )
        hashed_string _wipeEvent{};
        PROPERTY( Category = "Smear", DisplayName = "Tear Smear Strength", Min = 0.0, Tooltip = "Pigment transport per wet stamp of a fluid stream" )
        float32 _fluidSmearStrength{ 0.6f };
        PROPERTY( Category = "Damage", DisplayName = "Hit Paint Radius", Min = 0.0, Tooltip = "UV radius of the wound, blood and tear stamp of one hit" )
        float32 _hitPaintRadius{ 0.035f };
        PROPERTY( DefaultName, Category = "Damage", DisplayName = "Wound Channel", Tooltip = "Surface channel a hit paints on the skin" )
        hashed_string _woundChannel{ "Wound" };
        PROPERTY( DefaultName, Category = "Damage", DisplayName = "Hit Stain Channel", Tooltip = "Surface channel a hit paints on skin and clothing (only when the content rules show blood)" )
        hashed_string _hitStainChannel{ "Blood" };
        PROPERTY( DefaultName, Category = "Damage", DisplayName = "Tear Channel", Tooltip = "Surface channel that cuts the clothing (Clothing Damage)" )
        hashed_string _tearChannel{ "Tear" };
        PROPERTY( DefaultName, Category = "Flush", DisplayName = "Flush Trigger", Tooltip = "Animator curve or manual trigger that raises the emotional flush" )
        hashed_string _flushTrigger{ "Flush" };
        PROPERTY( DefaultName, Category = "Flush", DisplayName = "Flush Channel", Tooltip = "Surface channel the flush raises" )
        hashed_string _flushChannel{ "Flush" };
        PROPERTY( DefaultName, Category = "Flush", DisplayName = "Snow Channel", Tooltip = "Surface channel whose snow gives the cold flush" )
        hashed_string _snowChannel{ "Snow" };
        PROPERTY( Category = "Flush", DisplayName = "Flush Tag", Tooltip = "Game tag that raises the flush while the object has it (empty: none)" )
        TagID _flushTag{};
        PROPERTY( Category = "Flush", DisplayName = "Run Flush Speed", Min = 0.0, Tooltip = "Moving faster than this (m/s) builds up an exercise flush" )
        float32 _runFlushSpeed{ 3.5f };

        PROPERTY( NoSave )
        vector<FluidStream> _listFluid;
        PROPERTY( NoSave )
        vector<ManualTrigger> _listManualTrigger;
        PROPERTY( CustomSave )
        vector<SkinLayerSmearState> _listSmear; ///< 해석의 피부 층 순서
        PROPERTY( CustomSave )
        DeferredStateRestore _restore; ///< 프로필을 적용하기 전에 받은 상태
        PROPERTY( NoSave )
        vector<float32> _listSmearResistance;
        PROPERTY( NoSave )
        vector<PendingHit> _listPendingHit;
        PROPERTY( NoSave )
        optional<float3> _lastPosition; ///< 지난 갱신의 자리(운동 홍조의 속력)
        PROPERTY( NoSave )
        float32      _runFlush;           ///< 0..1, 빠르게 움직이면 오르고 쉬면 내린다
        Subscription _hitSubscription;    ///< 맞음 사건 구독(`handleHit`)
        Subscription _notifySubscription; ///< 애니메이션 알림 사건 구독(`handleAnimationNotify`)
        PROPERTY( NoSave )
        Countdown _luminanceHold; ///< 켜져 있는 동안은 눈 밝기를 다시 재지 않는다(`updatePupil`)
        PROPERTY( NoSave )
        float3 _pendingImpulse;
        PROPERTY( NoSave )
        uint64 _appliedHash;
        PROPERTY( NoSave )
        uint32 _appliedRevision; ///< 프로필을 건 때의 외형 데이터 판(`AppearanceDatabase::getRevision`)
        PROPERTY( NoSave )
        float32 _pendingSeconds;
        PROPERTY( NoSave, ReadOnly, Watch = "Body.FootLift", Tooltip = "Heel foot lift (m) the target's body dynamics hands to foot IK" )
        float32 _footLift{ 0.0f };
        PROPERTY( NoSave, ReadOnly, Watch = "Body.PupilSize", Tooltip = "Pupil size (0..1) after light adaptation and emotion" )
        float32 _pupilSize{ 0.5f };
        PROPERTY( NoSave, ReadOnly, Watch = "Body.EyeLuminance", Tooltip = "Light measured at the eye (sun when unoccluded, ambient, point lights)" )
        float32 _eyeLuminance{ 0.0f };
        PROPERTY( NoSave )
        float32 _motionScale;
        PROPERTY( NoSave )
        float32 _pendingWipe;
        PROPERTY( Category = "Damage", DisplayName = "Clothing Damage", Tooltip = "Hits also tear the clothing. Enable only on adult characters" )
        uint8 _bClothingDamage : 1;
        PROPERTY( NoSave )
        uint8 _bJiggleApplied : 1;
    };
} // namespace sw
