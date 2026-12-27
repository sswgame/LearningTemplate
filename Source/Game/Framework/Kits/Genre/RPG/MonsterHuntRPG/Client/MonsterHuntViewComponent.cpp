#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/Client/MonsterHuntHUDViewModel.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/Component/MonsterHuntGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MonsterHuntClueDef;

    class GameModeInput;
    class GameObjectManager;
    class MonsterHuntGameModeComponent;
    class MonsterHuntHUDViewModel;

    /**
     * @class MonsterHuntViewComponent
     * @brief 흥정 · 걷기 · 조사 · 공격 · 회피 · 표식 · 오일 · 물약 액션을 디렉터 명령으로 넘기고 판을 그립니다.
     */
    REFLECT( Category = "MonsterHuntRPG", DisplayName = "Monster Hunt Avatar",
             Tooltip = "Client side of a MonsterHuntRPG contract: sends commands to the Monster Hunt Game Mode on the same object, draws clues and the monster and fills the HUD" )
    class MonsterHuntViewComponent : public GameModeViewComponent
    {
    private:
        // 모습의 크기(m)입니다.
        static constexpr float3 kHunterScale  = float3( 1.2f, 1.2f, 1.2f );
        static constexpr float3 kMonsterScale = float3( 2.4f, 2.0f, 2.4f );
        static constexpr float3 kClueSize     = float3( 0.4f, 0.3f, 0.4f );

        /** @brief 보이는 정수(소수는 올림)입니다. */
        static int32 toDisplayValue( float32 value ) { return MathUtil::roundToIntClamped<int32>( MathUtil::ceil( value ) ); }

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit MonsterHuntViewComponent( GameObject& owner );
        ~MonsterHuntViewComponent() override;

    protected:
        /** @brief 세운 모습을 지웁니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 HUD · 그리기를 합니다. */
        void updateAvatar( GameObjectManager& manager, MonsterHuntGameModeComponent& director );
        void submitInput( const GameModeInput& input, MonsterHuntGameModeComponent& director ) const;
        void updateHUD( const MonsterHuntGameModeComponent& director, bool bClueNearby );
        /** @brief 감각 안의 단서(@p listClue) · 사냥꾼 · 괴물을 그립니다. */
        void draw( const MonsterHuntGameModeComponent& director, const vector<const MonsterHuntClueDef*>& listClue, GameObjectManager& manager );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that walks the hunter (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Fast Action", Tooltip = "InputMap action of the fast attack; accepts the offer while haggling (required)" )
        hashed_string _fastAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Strong Action", Tooltip = "InputMap action of the strong attack; asks for more while haggling (required)" )
        hashed_string _strongAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dodge Action", Tooltip = "InputMap action that dodges (required)" )
        hashed_string _dodgeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Sign Action", Tooltip = "InputMap action that casts the sign (required)" )
        hashed_string _signAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Oil Action", Tooltip = "InputMap action that oils the blade (required)" )
        hashed_string _oilAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Potion Action", Tooltip = "InputMap action that drinks the potion (required)" )
        hashed_string _potionAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Investigate Action", Tooltip = "InputMap action that investigates the nearest open clue (required)" )
        hashed_string _investigateAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Alternate Sign Action", Tooltip = "InputMap action that casts the alternate sign (required)" )
        hashed_string _alternateSignAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Learn Action", Tooltip = "InputMap action that learns the next skill (required)" )
        hashed_string _learnAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Brew Action", Tooltip = "InputMap action that brews from the bag (required)" )
        hashed_string _brewAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Mutagen Action", Tooltip = "InputMap action that slots the next mutagen (required)" )
        hashed_string _mutagenAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Bomb Action", Tooltip = "InputMap action that throws the bomb (required)" )
        hashed_string _bombAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Book Action", Tooltip = "InputMap action that reads the bestiary book (required)" )
        hashed_string _bookAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Adrenaline Action", Tooltip = "InputMap action that spends the adrenaline points (required)" )
        hashed_string _adrenalineAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Roll Action", Tooltip = "InputMap action that rolls (required)" )
        hashed_string _rollAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Train Action", Tooltip = "InputMap action that trains the hunter level (required)" )
        hashed_string _trainAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Unequip Action", Tooltip = "InputMap action that takes the first skill out of its slot (required)" )
        hashed_string _unequipAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Job Action", Tooltip = "InputMap action that takes the next hunter job (required)" )
        hashed_string _jobAction{};

        PROPERTY( Required, Category = "View", DisplayName = "Body Prefab", Tooltip = "Prefab with one mesh, feet at its origin and one metre tall, spawned for the hunter" )
        AssetRef<PrefabAsset> _bodyPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Monster Prefab", Tooltip = "Prefab with one mesh, feet at its origin and one metre tall, spawned for every monster the view shows" )
        AssetRef<PrefabAsset> _monsterPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Marker Prefab", Tooltip = "One-metre cube prefab, spawned for every marker the view shows" )
        AssetRef<PrefabAsset> _markerPrefab{};
        PROPERTY( Required, Category = "Look", DisplayName = "Hunter Color" )
        SRGBColor _hunterColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Monster Color" )
        SRGBColor _monsterColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Clue Color" )
        SRGBColor _clueColor{};

        PROPERTY( Transient )
        PrefabViewPool _bodies;
        PROPERTY( Transient )
        PrefabViewPool _monsters;
        PROPERTY( Transient )
        PrefabViewPool _markers;
        PROPERTY( Transient )
        unique_ptr<MonsterHuntHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다)
        PROPERTY( Transient )
        vector<const MonsterHuntClueDef*> _listClue; ///< 감각 안의 단서. 프레임마다 비우고 다시 채운다(버퍼만 재사용한다 — 카탈로그의 것이라 프레임을 넘겨 쥐지 않는다)
        PROPERTY( Transient, ReadOnly, Watch = "MonsterHunt.HighlightedClues", Tooltip = "Clue markers the view shows now" )
        int32 _highlightedClueCount{ 0 };
    };

    MonsterHuntViewComponent::MonsterHuntViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&MonsterHuntViewComponent::updateAvatar, &MonsterHuntViewComponent::submitInput>() )
        , _bodies{}
        , _monsters{}
        , _markers{}
        , _hudViewModel{}
        , _listClue{}
    {
    }

    MonsterHuntViewComponent::~MonsterHuntViewComponent() = default;

    void MonsterHuntViewComponent::destroyViews( GameObjectManager& manager )
    {
        _bodies.destroyAll( manager );
        _monsters.destroyAll( manager );
        _markers.destroyAll( manager );
    }

    void MonsterHuntViewComponent::updateAvatar( GameObjectManager& manager, MonsterHuntGameModeComponent& director )
    {
        dispatchInput( manager, director );
        _listClue.clear();
        if ( director.getPhase() == MonsterHuntPhase::Investigate )
            director.collectNearbyClues( _listClue );
        updateHUD( director, _listClue.empty() == false );
        drawFrame( std::tie( _bodies, _monsters, _markers ), manager, &MonsterHuntViewComponent::draw, director, _listClue, manager );
    }

    void MonsterHuntViewComponent::submitInput( const GameModeInput& input, MonsterHuntGameModeComponent& director ) const
    {
        // 지금 단계에 맞지 않거나 쓸 수 없는 명령(쿨다운 · 스태미나 · 빈 물약)은 디렉터가 거절하고 판은 그대로다.
        (void)director.submitMove( input.getVector2D( _moveAction ) );
        const bool bHaggle = director.getPhase() == MonsterHuntPhase::Haggle;
        if ( input.wasActionTriggered( _fastAction ) )
            (void)( bHaggle ? director.submitAccept() : director.submitAttack( false ) );
        if ( input.wasActionTriggered( _strongAction ) )
            (void)( bHaggle ? director.submitRaise() : director.submitAttack( true ) );
        if ( input.wasActionTriggered( _dodgeAction ) )
            (void)director.submitDodge();
        if ( input.wasActionTriggered( _signAction ) )
            (void)director.submitSign( false );
        if ( input.wasActionTriggered( _alternateSignAction ) )
            (void)director.submitSign( true );
        if ( input.wasActionTriggered( _learnAction ) )
            (void)director.submitLearnSkill();
        if ( input.wasActionTriggered( _brewAction ) )
            (void)director.submitBrew();
        if ( input.wasActionTriggered( _mutagenAction ) )
            (void)director.submitMutagen();
        if ( input.wasActionTriggered( _oilAction ) )
            (void)director.submitOil();
        if ( input.wasActionTriggered( _potionAction ) )
            (void)director.submitPotion();
        if ( input.wasActionTriggered( _investigateAction ) )
            (void)director.submitInvestigate();
        if ( input.wasActionTriggered( _bombAction ) )
            (void)director.submitBomb();
        if ( input.wasActionTriggered( _bookAction ) )
            (void)director.submitReadBook();
        if ( input.wasActionTriggered( _adrenalineAction ) )
            (void)director.submitAdrenaline();
        if ( input.wasActionTriggered( _rollAction ) )
            (void)director.submitRoll();
        if ( input.wasActionTriggered( _trainAction ) )
            (void)director.submitLevelUp();
        if ( input.wasActionTriggered( _unequipAction ) )
            (void)director.submitUnequip();
        if ( input.wasActionTriggered( _jobAction ) )
            (void)director.submitNextJob();
    }

    void MonsterHuntViewComponent::updateHUD( const MonsterHuntGameModeComponent& director, bool bClueNearby )
    {
        (void)ensureHUDViewModel( _hudViewModel );
        _hudViewModel->setPhase( director.getPhase(), director.getMatchResult() );
        _hudViewModel->setReward( director.getReward() );
        _hudViewModel->setHunter( director.getPlayerHP(), toDisplayValue( director.getCombat().getStamina().getValue() ) );
        _hudViewModel->setMonster( director.getMonsterHP(), director.isWeaknessKnown() );
        _hudViewModel->setAlchemy( director.getOilHits(), toDisplayValue( director.getToxicity() ) );
        _hudViewModel->setSkills( director.getSkills().getPoints(), director.getSignIntensity() );
        _hudViewModel->setClues( director.getFoundClueCount(), bClueNearby );
    }

    void MonsterHuntViewComponent::draw( const MonsterHuntGameModeComponent& director, const vector<const MonsterHuntClueDef*>& listClue, GameObjectManager& manager )
    {
        _highlightedClueCount = static_cast<int32>( listClue.size() );
        for ( const MonsterHuntClueDef* pClue : listClue )
        {
            _markers.showStanding( manager, _markerPrefab, AbsolutePosition{ pClue->_position }, kClueSize, _clueColor );
        }
        (void)_bodies.show( manager, _bodyPrefab, director.getPlayerPosition(), kHunterScale, 0.0f, _hunterColor ); // 실패는 배치가 한 번 알린다
        if ( director.getPhase() == MonsterHuntPhase::Hunt && director.isMatchEnded() == false )
            (void)_monsters.show( manager, _monsterPrefab, director.getMonsterPosition(), kMonsterScale, 0.0f, _monsterColor );
    }
} // namespace sw

#include "MonsterHuntViewComponent.cpp.gen.inl"
