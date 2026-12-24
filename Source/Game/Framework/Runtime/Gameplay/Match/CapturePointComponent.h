/**
 * @file CapturePointComponent.h
 * @brief 점령 거점입니다. 반지름 안의 두 편 사람 수(태그)로 게이지를 채워 거점의 주인을 바꿉니다(`ObjectiveRules::advanceCapture`).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class CapturePointComponent
     * @brief 거점 하나입니다. 소유자 자리에서 수평 거리 `_radius` 안에 있는 켜진 오브젝트를 편 태그로 셉니다.
     * @details 남의 오브젝트를 읽으므로 셈은 틱 뒤 게임 스레드에서 고정 걸음마다 합니다.
     */
    REFLECT( Category = "Match", DisplayName = "Capture Point", Tooltip = "Two teams fight over this spot; the side present alone fills the capture gauge" )
    class SW_GAME_API CapturePointComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CapturePointComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit CapturePointComponent( GameObject& owner );
        ~CapturePointComponent() override = default;

        void onTick( TickContext& context ) override;

        int32 getOwnerTeam() const { return _ownerTeam; }

        /** @brief @p center 에서 수평 거리 @p radius 안에서 @p tags 를 가진 켜진 오브젝트 수입니다(@p center 자신 제외). 게임 스레드, 틱 밖. */
        static int32 countPresent( const GameObjectManager& manager, const TagContainer& tags, const GameObject& center, float32 radius,
                                   vector<GameObject*>& inoutListTagged );

    private:
        void queueStep() { ++_pendingStepCount; }
        /** @brief 쌓인 걸음만큼 점령을 흘립니다. 게임 스레드, 틱 밖. */
        void advance( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Capture Point", DisplayName = "Radius", Min = 0.0, Units = m )
        float32 _radius{ 5.0f };
        PROPERTY( Category = "Capture Point", DisplayName = "Capture Time", Min = 0.01, Units = s, Tooltip = "Time for one person to take the point" )
        Duration _captureTime{ Duration::fromSeconds( 8 ) };
        PROPERTY( Category = "Capture Point", DisplayName = "First Team Tags" )
        TagContainer _firstTeamTags{};
        PROPERTY( Category = "Capture Point", DisplayName = "Second Team Tags" )
        TagContainer _secondTeamTags{};

        PROPERTY( RuntimeState, Category = "Capture Point", DisplayName = "Owner Team", Tooltip = "Runtime, -1 is nobody" )
        int32 _ownerTeam{ kNoTeam };
        PROPERTY( RuntimeState, Category = "Capture Point", DisplayName = "Capturing Team", Tooltip = "Runtime" )
        int32 _capturingTeam{ kNoTeam };
        PROPERTY( RuntimeState, Category = "Capture Point", DisplayName = "Progress", Tooltip = "Runtime" )
        float32 _progress{ 0.0f };
        PROPERTY( RuntimeState, Category = "Capture Point", DisplayName = "First Count", Tooltip = "Runtime" )
        int32 _firstCount{ 0 };
        PROPERTY( RuntimeState, Category = "Capture Point", DisplayName = "Second Count", Tooltip = "Runtime" )
        int32 _secondCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 };
        PROPERTY( Transient )
        vector<GameObject*> _listTagged{};
    };
} // namespace sw
