/**
 * @file HideSeekComponent.h
 * @brief 숨바꼭질 판 하나입니다. 소유자 둘레의 참가자 · 미끼(태그)로 `HideSeekState` 를 라운드마다 흘립니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Gameplay/Match/HideSeekState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class HideSeekComponent
     * @brief 술래 편은 `_catchRadius` 안의 참가자를 잡고(잡힌 사람도 술래가 된다), 미끼를 건드리면 한 번씩 시간 벌점을 받습니다.
     * @details 남의 오브젝트를 읽으므로 셈은 틱 뒤 게임 스레드에서 고정 걸음마다 합니다.
     */
    REFLECT( Category = "Match", DisplayName = "Hide And Seek", Tooltip = "Seekers catch hiders, caught hiders join them, wrong picks cost time" )
    class SW_GAME_API HideSeekComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HideSeekComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit HideSeekComponent( GameObject& owner );
        ~HideSeekComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        void queueStep() { ++_pendingStepCount; }
        /** @brief 쌓인 걸음만큼 판을 흘립니다. 게임 스레드, 틱 밖. */
        void advance( GameObjectManager& manager );
        /** @brief @p tags 를 가진 켜진 오브젝트 가운데 판 반지름 안의 것을 오브젝트 번호 차례로 모읍니다. */
        void collectInArena( const GameObjectManager& manager, const TagContainer& tags, vector<GameObject*>& outListObject );
        /** @brief 술래 편 누군가의 잡는 반지름 안이면 true 입니다. */
        bool isNearSeeker( const GameObject& target ) const;
        /** @brief 한 걸음입니다. 잡기 · 벌점 · 끝 판정 차례입니다. */
        void advanceStep();
        /** @brief 새 라운드를 열어 첫 술래를 세웁니다. */
        void startRound();

    private:
        PROPERTY( Category = "Hide And Seek", DisplayName = "Player Tags" )
        TagContainer _playerTags{};
        PROPERTY( Category = "Hide And Seek", DisplayName = "Decoy Tags", Tooltip = "Props that cost the seekers time when picked" )
        TagContainer _decoyTags{};
        PROPERTY( Category = "Hide And Seek", DisplayName = "Arena Radius", Min = 0.0, Units = m )
        float32 _arenaRadius{ 30.0f };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Catch Radius", Min = 0.0, Units = m )
        float32 _catchRadius{ 1.5f };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Seek Time", Min = 0.01, Units = s )
        Duration _seekTime{ Duration::fromSeconds( 120 ) };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Wrong Penalty", Min = 0.0, Units = s )
        Duration _wrongPenalty{ Duration::fromSeconds( 10 ) };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Round Count", Min = 1 )
        int32 _roundCount{ 1 };
        PROPERTY( Category = "Hide And Seek", DisplayName = "Intermission", Min = 0.0, Units = s )
        Duration _intermission{ Duration::fromSeconds( 5 ) };

        PROPERTY( RuntimeState )
        vector<uint64> _listSeeker{};
        PROPERTY( RuntimeState )
        vector<uint64> _listPickedDecoy{};
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Round", Tooltip = "Runtime, from 0" )
        int32 _round{ 0 };
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Winner", Tooltip = "Runtime, 0 seekers, 1 hiders, -1 none" )
        int32 _winner{ kNoTeam };
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Seekers", Tooltip = "Runtime, seekers including caught hiders" )
        int32 _seekerCount{ 0 };
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Wrong Picks", Tooltip = "Runtime, wrong picks this round" )
        int32 _wrongPickCount{ 0 };
        PROPERTY( RuntimeState )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _restElapsed{ 0.0f };
        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 };
        PROPERTY( Transient )
        vector<GameObject*> _listPlayer{};
        PROPERTY( Transient )
        vector<GameObject*> _listDecoy{};
    };
} // namespace sw
