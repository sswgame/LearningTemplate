/**
 * @file FlashReactionComponent.h
 * @brief 섬광에 눈이 멀고 귀가 먹는 쪽입니다 — 플레이어는 화면 백화 · 먹먹한 소리, AI 는 시야 · 청각 마비.
 * @details 섬광탄(`FlashBangComponent`)이 거리 · 시선 각 · 가림으로 정한 세기를 `applyFlash` 로 걸고, 이 컴포넌트가 시간에 따라 풉니다.
 *          화면은 이 오브젝트를 따라가는 카메라 디렉터에만 덧칠한다(언리얼 Camera Fade · 유니티 로컬 Volume 가중치 자리). 광과민 설정(`gv_flashIntensityScale`)은 화면만 낮춘다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AIPerception;
    class GameObject;
    class GameObjectManager;

    /**
     * @class FlashReactionComponent
     * @brief 섬광의 눈 멂 · 귀 먹음 상태(0..1)를 들고 화면 · 소리 · AI 감각에 건다.
     */
    REFLECT( Category = "Combat", DisplayName = "Flash Reaction", Tooltip = "Blinded and deafened by flashbangs; whites out cameras following this object" )
    class SW_GAME_API FlashReactionComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( FlashReactionComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;
        /** @brief 이 세기부터 AI 가 보지 · 듣지 못합니다. */
        static constexpr float32 kSenseBlockThreshold = 0.35f;

        explicit FlashReactionComponent( GameObject& owner );
        ~FlashReactionComponent() override = default;

        void onTick( TickContext& context ) override;
        /** @brief 걸어 둔 화면 · 소리를 풉니다. */
        void onEndPlay() override;
        /** @brief 걸린 섬광을 풀고 스폰 상태로 되돌립니다(프리팹 풀). */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /** @brief 섬광 하나를 받습니다(게임 스레드, 틱 밖). 지금보다 약한 섬광은 남은 것을 줄이지 않습니다. */
        void applyFlash( float32 screenIntensity, float32 deafness );

        FUNCTION( Watch = "Flash.Blindness", Tooltip = "Flash blindness of the target object (0..1)" )
        float32 getBlindness() const { return _blindness; }
        FUNCTION( Watch = "Flash.Deafness", Tooltip = "Bang deafness of the target object (0..1)" )
        float32 getDeafness() const { return _deafness; }
        FUNCTION( Watch = "Flash.ScreenWeight", Tooltip = "White-out weight on the screen of the target object after the photosensitivity setting (0..1)" )
        float32 getScreenWeight() const { return _screenWeight; }
        bool    isBlinded() const { return _blindness >= kSenseBlockThreshold; }
        /** @brief 눈 자리(오브젝트 자리 + `_eyeHeight`)입니다. */
        float3 computeEyePosition() const;
        /** @brief 수평 시선 방향입니다 — 폰이면 조종 요, 아니면 오브젝트의 +Z. */
        float3 computeViewForward() const;

        /** @brief @p object 에 이 컴포넌트가 있으면 그 눈 멂 · 귀 먹음을 감각에 겁니다(감지 앞에서 부른다). */
        static void applyTo( AIPerception& perception, const GameObject& object );

    private:
        friend struct FlashReactionComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        void refreshValues();
        void present( GameObjectManager& manager );
        bool isDeafened() const { return _deafness >= kSenseBlockThreshold; }
        /** @brief 한 스텝(60 Hz)만큼 풉니다. */
        void stepOnce();

    private:
        PROPERTY( Category = "Flash", DisplayName = "Eye Height", Min = 0.0, Units = m )
        float32 _eyeHeight{ 1.6f };
        PROPERTY( Category = "Flash", DisplayName = "Blind Duration", Min = 0.0, Units = s, Tooltip = "How long a full-strength flash blinds; the second half fades out" )
        Duration _blindDuration{ Duration::fromSeconds( 5 ) };
        PROPERTY( Category = "Flash", DisplayName = "Deaf Duration", Min = 0.0, Units = s, Tooltip = "How long a full-strength bang deafens; the second half fades out" )
        Duration _deafDuration{ Duration::fromSeconds( 6 ) };
        PROPERTY( Category = "Flash", DisplayName = "Whiteout", Tooltip = "Look of the screen at full blindness (white-out and washed afterimage)" )
        PostProcessSettings _whiteout{};
        PROPERTY( Category = "Flash", DisplayName = "Shake Amplitude", Min = 0.0, Units = m, Tooltip = "Camera shake of the view following this object at full strength; fades with the flash" )
        float32 _shakeAmplitude{ 0.15f };

        PROPERTY( RuntimeState )
        float32 _blindPeak{ 0.0f };
        PROPERTY( RuntimeState, Units = s )
        float32 _blindLeft{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _deafPeak{ 0.0f };
        PROPERTY( RuntimeState, Units = s )
        float32 _deafLeft{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _blindness{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _deafness{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _screenWeight{ 0.0f };
        PROPERTY( Transient )
        uint8 _bPresented{ SW_FALSE }; ///< 화면 · 소리에 건 것이 있어 풀어야 한다
        PROPERTY( Transient )
        uint8 _bSoundApplied{ SW_FALSE }; ///< 먹먹함 스냅샷을 걸어 둔 채다
        PROPERTY( Transient )
        uint8 _bShakePending{ SW_FALSE }; ///< 새로 맞은 섬광의 흔들림을 아직 디렉터에 내지 않았다
    };
} // namespace sw
