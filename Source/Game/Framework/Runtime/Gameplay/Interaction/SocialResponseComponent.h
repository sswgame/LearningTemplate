/**
 * @file SocialResponseComponent.h
 * @brief 말 걸기 · 놀리기 · 달래기 · 도발을 받는 NPC 컴포넌트입니다(GTA 6 의 인사 · 조롱 · 진정 · 도발, 레드 데드 2 의 인사 · 맞서기).
 * @details 기분(-100..100) 하나가 반응의 정본입니다. 게임은 `getMoodState` 로 행동(상대를 안 하기 등)을 정합니다.
 *          놀림 · 도발은 `_rememberDays` 일 동안 기억해 그사이의 인사와 설득을 받지 않습니다(레드 데드 2 의 NPC 기억). 날짜는 씬의 판 상태(`GameStateComponent`)입니다.
 *          같은 오브젝트에 `GoodsDisplayComponent` 가 있으면 기분 단계를 `friendly_<n>` · `annoyed_<n>` · `angry_<n>` 메시로 보입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /** @brief 말을 거는 쪽이 고르는 행동입니다. */
    ENUM()
    enum class SocialVerb : uint8
    {
        Greet = 0, ///< 인사. 언짢은 상대에게는 통하지 않는다
        Taunt,     ///< 놀리기
        Calm,      ///< 달래기. 언짢음만 0 까지 푼다
        Provoke,   ///< 도발
        Count,
    };

    /** @brief 기분 값에서 나오는 반응 단계입니다. 글은 진열(`GoodsDisplayComponent`)이 보일 물건 id 다. */
    ENUM()
    enum class SocialMood : uint8
    {
        Friendly ENUMERATOR( Text = "friendly" ) = 0,
        Neutral  ENUMERATOR( Text = "neutral" ), ///< 아무것도 진열하지 않는다
        Annoyed  ENUMERATOR( Text = "annoyed" ),
        Angry    ENUMERATOR( Text = "angry" ),
    };

    /**
     * @class SocialResponseComponent
     * @brief 받은 행동으로 기분이 바뀌고 그 단계를 보입니다. 게임 스레드의 틱 밖에서 부릅니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Social Response", Tooltip = "Mood of a person you can greet, mock, calm or provoke" )
    class SW_GAME_API SocialResponseComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SocialResponseComponent );

        static constexpr int32 kMaxMood = 100; ///< 기분은 -kMaxMood .. kMaxMood

        explicit SocialResponseComponent( GameObject& owner );
        ~SocialResponseComponent() override = default;

        /** @brief 지금 기분의 반응을 보입니다. */
        void onBeginPlay() override;
        /** @brief 되살린 상태의 메시를 다시 보입니다(진열은 저장하지 않는다). */
        void onStateApplied( bool bRestored ) override;

        /** @brief 행동을 받아 기분을 바꾸고 반응을 보입니다. */
        void respond( SocialVerb verb );
        /** @brief 차림새 점수입니다. 차림의 격(`presence` 능력치 합)에서 때 · 피(표면 상태 값)를 뺍니다. */
        float32 computeAppearanceScore( float32 dirt, float32 blood, float32 presence ) const;
        /** @brief 다가온 사람의 차림새에 반응합니다. 점수가 좋으면 인사를, 나쁘면 도발을 받은 것처럼 기분이 바뀝니다. */
        void respondToAppearance( float32 dirt, float32 blood, float32 presence );
        /** @brief 설득 한 번입니다. 말솜씨 @p speech 에 차림새 점수를 더해 난이도를 넘어야 하고, 화난 상대는 듣지 않습니다. 기분은 바뀌지 않습니다. */
        bool tryPersuade( float32 speech, float32 appearanceScore ) const;

        float32    getReach() const { return _reach; }
        int32      getMood() const { return _mood; }
        SocialMood getMoodState() const { return computeState( _mood ); }
        FUNCTION( Watch = "Social.Remembers", Tooltip = "1 while the person still holds a mockery or provocation against you" )
        bool hasMemory() const;

    private:
        /** @brief 같은 오브젝트의 진열(`GoodsDisplayComponent`)에 지금 반응을 넣습니다. */
        void showReaction();
        /** @brief @p verb 를 받은 뒤의 기분입니다. @p change 는 그 행동의 변화량입니다(조롱 · 도발은 음수). */
        FUNCTION( TestCallable )
        static int32 computeMood( int32 mood, SocialVerb verb, int32 change );
        /** @brief 기분 값의 반응 단계입니다. */
        FUNCTION( TestCallable )
        static SocialMood computeState( int32 mood );
        /** @brief @p rememberEnd(끝나는 날 + 1, 0 은 없음)의 기억이 @p day 에 남았는지입니다. */
        FUNCTION( TestCallable )
        static bool isRememberedOn( int32 rememberEnd, int32 day ) { return rememberEnd > 0 && day < rememberEnd - 1; }

    private:
        PROPERTY( Category = "Social", DisplayName = "Reach", Min = 0.1, Tooltip = "How near the player must be to talk to this person", Units = m, Meta = "Shape=Sphere" )
        float32 _reach{ 2.5f };
        PROPERTY( Category = "Social", DisplayName = "Greet Change", Tooltip = "Mood change of a greeting" )
        int32 _greetChange{ 25 };
        PROPERTY( Category = "Social", DisplayName = "Taunt Change", Tooltip = "Mood change of being mocked" )
        int32 _tauntChange{ -25 };
        PROPERTY( Category = "Social", DisplayName = "Calm Change", Tooltip = "Mood change of being calmed (only lifts a bad mood, up to neutral)" )
        int32 _calmChange{ 30 };
        PROPERTY( Category = "Social", DisplayName = "Provoke Change", Tooltip = "Mood change of being provoked" )
        int32 _provokeChange{ -40 };
        PROPERTY( Category = "Social", DisplayName = "Dirt Weight", Min = 0.0, Tooltip = "Appearance score lost per unit of dirt on the approacher" )
        float32 _dirtWeight{ 10.0f };
        PROPERTY( Category = "Social", DisplayName = "Blood Weight", Min = 0.0, Tooltip = "Appearance score lost per unit of blood on the approacher" )
        float32 _bloodWeight{ 20.0f };
        PROPERTY( Category = "Social", DisplayName = "Welcome Score", Tooltip = "At or above this appearance score the person greets the approacher" )
        float32 _welcomeScore{ 5.0f };
        PROPERTY( Category = "Social", DisplayName = "Provoke Score", Tooltip = "At or below this appearance score the person takes offence" )
        float32 _provokeScore{ -5.0f };
        PROPERTY( Category = "Social", DisplayName = "Persuade Difficulty", Tooltip = "Speech plus appearance score needed to persuade this person" )
        float32 _persuadeDifficulty{ 10.0f };
        PROPERTY( RuntimeState, Watch = "Social.Mood", Tooltip = "Mood (-100..100) of the SocialResponseComponent on target" )
        int32 _mood{ 0 };
        PROPERTY( Category = "Social", DisplayName = "Remember Days", Min = 0, Tooltip = "Game days a mockery or provocation is remembered" )
        int32 _rememberDays{ 3 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _rememberEnd{ 0 };
    };
} // namespace sw
