/**
 * @file KillcamComponent.h
 * @brief 킬캠 — 판정이 끝낸 발을 고정 용량으로 기록하고, 고른 발을 그 오브젝트의 카메라로 연출 재생합니다(탄 따라가기 → 명중 클로즈업 → 게임 카메라로 돌아감).
 * @details 연출 전용 재생이다: 기록(`KillcamShot`)만 읽고 피해 · 물리 · 입력 · 네트워크를 다시 돌리지 않는다. 화면은 엔진 카메라 레지스트리의 컷 카메라(`CameraRegistry::setCutCamera`)로 덮고,
 *          끝나거나 건너뛰면(`skip`) 푼다 — 시퀀서 카메라 컷과 같은 길이라 게임 카메라가 원래 규칙으로 돌아간다. 길이는 설정의 상한에서 자른다(`KillcamSettings::_max`).
 *          서버 권위 게임은 서버가 정한 명중을 받아 `recordShot` 에 넣고, 관전 · 재접속은 기록이 고정 용량이라 마지막 몇 발만 남는다(오래된 발은 덮인다).
 *          배치: 씬에 카메라(`CameraComponent`, 역할 Custom)와 이 컴포넌트를 단 오브젝트 하나 — 카메라가 없으면 재생은 오류로 멈춘다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Combat/Killcam/KillcamShot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @class KillcamComponent @brief 킬캠 기록과 연출 재생입니다. 파일 머리말 참고. */
    REFLECT( Category = "Combat", DisplayName = "Killcam", Tooltip = "Records resolved shots and replays one through this object's camera (bullet follow, hit close-ups)" )
    class SW_GAME_API KillcamComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( KillcamComponent );

        explicit KillcamComponent( GameObject& owner );
        ~KillcamComponent() override = default;

        void onEndPlay() override;
        /** @brief 기록과 재생 중인 발의 자리를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;
        void onTick( TickContext& context ) override;

        /** @brief 판정이 끝낸 발 하나를 기록합니다. 가득 차면 가장 오래된 발을 덮는다. */
        void recordShot( const KillcamShot& shot );
        /** @brief 쓰러뜨린 발 가운데 가장 최근 것을 재생합니다. 없거나 카메라가 없으면(오류) false 입니다. */
        bool playLastKill();
        /** @brief 기록 @p shot 을 재생합니다. 오브젝트에 카메라가 없으면 오류를 남기고 false 입니다. */
        bool play( const KillcamShot& shot );
        /** @brief 재생을 끝내고 게임 카메라를 돌려줍니다(건너뛰기). */
        void skip();

        FUNCTION( Watch = "Killcam.Playing", Tooltip = "1 while the first killcam replays a shot" )
        bool isPlaying() const { return _bPlaying == SW_TRUE; }
        FUNCTION( Watch = "Killcam.ShotCount", Tooltip = "Shots the first killcam keeps" )
        uint32 getShotCount() const { return static_cast<uint32>( _listShot.size() ); }
        /** @brief 가장 최근 기록의 명중 수입니다(관통탄이면 2 이상). */
        FUNCTION( Watch = "Killcam.LastHitCount", Tooltip = "Hits of the most recent recorded shot (2 or more for a piercing shot)" )
        uint32 getLastHitCount() const;
        /** @brief 지금 재생 순간의 단계입니다(재생 중이 아니면 Done). */
        FUNCTION( Watch = "Killcam.Phase", Tooltip = "KillcamPhase name of the first killcam replay" )
        KillcamPhase           getPhase() const { return _pose._phase; }
        const KillcamSettings& getSettings() const { return _settings; }
        /** @brief 재생 중인 발과 이 순간의 자세입니다(재생 중이 아니면 마지막 값) — 명중 연출(X선)이 읽는다. */
        const KillcamShot& getPlayingShot() const { return _playing; }
        const KillcamPose& getPose() const { return _pose; }

        /** @brief 씬의 킬캠(씬에 하나, 쏘는 쪽이 기록을 넣을 곳)입니다. 없으면 nullptr 입니다. 킬캠이 없는 씬은 기록하지 않는다. 둘 이상이면 오류를 남기고 nullptr 이다(어느 쪽에 기록할지 등록 순서로 고르지 않는다). 레지스트리를 읽어 씬을 훑지 않는다. */
        static KillcamComponent* findInScene( const GameObjectManager& manager );

    private:
        /** @brief 지금 순간의 카메라를 오브젝트에 놓습니다. */
        void applyPose();

    private:
        PROPERTY( Category = "Killcam", DisplayName = "Settings", Tooltip = "Follow speed, distances, hold and the longest killcam" )
        KillcamSettings _settings{};
        PROPERTY( Category = "Killcam", DisplayName = "Shot Capacity", Min = 1, Max = 64, Tooltip = "Recent shots kept; older shots are overwritten" )
        uint32 _shotCapacity{ 8 };

        PROPERTY( Transient )
        vector<KillcamShot> _listShot; ///< 기록(가장 오래된 것이 앞)
        PROPERTY( Transient )
        KillcamShot _playing; ///< 재생 중인 발(사본 — 기록이 덮여도 끝까지 간다)
        PROPERTY( Transient )
        KillcamPose _pose; ///< 지금 순간
        PROPERTY( Transient )
        float32      _elapsed;   ///< 재생한 시간(초)
        Subscription _cameraCut; ///< 재생 동안 쥔 컷 자리(`CameraRegistry::setCutCamera`)
        PROPERTY( Transient )
        uint8                  _bPlaying : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
