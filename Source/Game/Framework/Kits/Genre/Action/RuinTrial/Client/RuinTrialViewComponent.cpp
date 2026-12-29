#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/RuinTrial/Component/RuinTrialGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialCatalog.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        /** @brief 지금 큐에 맞는 안내 글의 현지화 키입니다. 큐가 없으면 위험 공격과 거인의 예고를 알리고, 그것도 없으면 빈 글입니다. */
        const utf8* findCueText( const RuinTrialEncounter& encounter )
        {
            switch ( encounter.getCue() )
            {
                case RuinTrialCue::Ready:
                    return SW_LOCKEYREF( "RuinTrial", "CueReady" );
                case RuinTrialCue::Feint:
                    return SW_LOCKEYREF( "RuinTrial", "CueFeint" );
                case RuinTrialCue::Strike:
                    return SW_LOCKEYREF( "RuinTrial", "CueStrike" );
                case RuinTrialCue::None:
                    break;
            }
            switch ( encounter.findCounterMove() )
            {
                case CounterMove::StepIn:
                    return SW_LOCKEYREF( "RuinTrial", "PerilThrust" );
                case CounterMove::Jump:
                    return SW_LOCKEYREF( "RuinTrial", "PerilSweep" );
                case CounterMove::None:
                    break;
            }
            return encounter.isBossWindingUp() ? SW_LOCKEYREF( "RuinTrial", "BossWindUp" ) : "";
        }
    } // namespace

    /**
     * @class RuinTrialViewComponent
     * @brief 폐허 시련의 클라이언트 쪽입니다. 입력을 디렉터에 내고 플레이어 · 적 · 거인 · 분신 · 혈흔(잔상) · 메시지 · 바람 줄기를 보이며, 흑백 화면은 카메라 채도 0 으로 겁니다.
     * @details 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둡니다.
     */
    REFLECT( Category = "RuinTrial", DisplayName = "Ruin Trial View", Tooltip = "Client side of a ruin trial: shows fighters, giant, phantoms, bloodstain, messages and the guiding wind, and sends input" )
    class RuinTrialViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kBossScale   = 3.0f;
        static constexpr float32 kMarkerScale = 0.5f;
        static constexpr float32 kFlatHeight  = 0.1f;
        static constexpr float32 kMountLift   = 1.0f;
        static constexpr float32 kClimbLift   = 3.0f;
        static constexpr float32 kWindSpacing = 1.5f;
        static constexpr int32   kWindBlocks  = 4;

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit RuinTrialViewComponent( GameObject& owner );
        ~RuinTrialViewComponent() override;

    protected:
        void destroyViews( GameObjectManager& manager ) override;

    private:
        void updateView( GameObjectManager& manager, RuinTrialGameModeComponent& director );
        void submitInput( const GameModeInput& input, RuinTrialGameModeComponent& director );
        void showTrial( GameObjectManager& manager, const RuinTrialGameModeComponent& director );
        void applyMonochrome( GameObjectManager& manager, bool bMonochrome );
        void updateHUD( const RuinTrialGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Roll Action" )
        hashed_string _rollAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Jump Action", Tooltip = "Jump over a sweep" )
        hashed_string _jumpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Guard Action", Tooltip = "Press to parry, hold to guard or hang on while climbing" )
        hashed_string _guardAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Mount Action" )
        hashed_string _mountAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Interact Action", Tooltip = "Summon sign, climb, let go" )
        hashed_string _interactAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Stance Action" )
        hashed_string _stanceAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Transform Action" )
        hashed_string _transformAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Clone Action" )
        hashed_string _cloneAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Immobilize Action" )
        hashed_string _immobilizeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Standoff Action" )
        hashed_string _standoffAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Message Action" )
        hashed_string _messageAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Phrase Action" )
        hashed_string _phraseAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Word Action" )
        hashed_string _wordAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Flask Action" )
        hashed_string _flaskAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Gear Action" )
        hashed_string _gearAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Start Action" )
        hashed_string _startAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Monochrome Action" )
        hashed_string _monochromeAction{};
        PROPERTY( Required, Category = "View", DisplayName = "Camera Name" )
        hashed_string _cameraName{};
        PROPERTY( Category = "View", DisplayName = "Fighter Prefab", Required )
        AssetRef<PrefabAsset> _fighterPrefab{};
        PROPERTY( Category = "View", DisplayName = "Block Prefab", Required )
        AssetRef<PrefabAsset> _blockPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Foe Color" )
        SRGBColor _foeColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Flee Color" )
        SRGBColor _fleeColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Giant Color" )
        SRGBColor _bossColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Phantom Color" )
        SRGBColor _phantomColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Stain Color" )
        SRGBColor _stainColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Message Color" )
        SRGBColor _messageColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Wind Color" )
        SRGBColor _windColor{};

        PROPERTY( NoSave )
        PrefabViewPool _fighterViews;
        PROPERTY( NoSave )
        PrefabViewPool _blockViews;
        PROPERTY( NoSave )
        uint8                  _bMonochromeShown : 1;
        [[maybe_unused]] uint8 _reserved         : 7;
    };

    RuinTrialViewComponent::RuinTrialViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&RuinTrialViewComponent::updateView, &RuinTrialViewComponent::submitInput>() )
        , _fighterViews{ *this }
        , _blockViews{ *this }
        , _bMonochromeShown{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    RuinTrialViewComponent::~RuinTrialViewComponent() = default;

    void RuinTrialViewComponent::destroyViews( GameObjectManager& manager )
    {
        if ( _bMonochromeShown == SW_TRUE )
            applyMonochrome( manager, false );
    }

    void RuinTrialViewComponent::updateView( GameObjectManager& manager, RuinTrialGameModeComponent& director )
    {
        if ( director.isStarted() == false )
            return;
        dispatchInput( manager, director );
        drawFrame( manager, &RuinTrialViewComponent::showTrial, manager, director );
        if ( director.isMonochrome() != ( _bMonochromeShown == SW_TRUE ) )
            applyMonochrome( manager, director.isMonochrome() );
        updateHUD( director );
    }

    void RuinTrialViewComponent::applyMonochrome( GameObjectManager& manager, bool bMonochrome )
    {
        GameObject* const      pObject = manager.findGameObjectByName( _cameraName );
        CameraComponent* const pCamera = pObject != nullptr ? pObject->getComponent<CameraComponent>() : nullptr;
        if ( pCamera == nullptr )
            return;
        PostProcessSettings values = pCamera->getPostProcess();
        values._saturation         = bMonochrome ? 0.0f : 1.0f;
        pCamera->setPostProcess( values );
        _bMonochromeShown = bMonochrome ? SW_TRUE : SW_FALSE;
    }

    void RuinTrialViewComponent::submitInput( const GameModeInput& input, RuinTrialGameModeComponent& director )
    {
        if ( input.wasActionTriggered( _monochromeAction ) )
            director.toggleMonochrome();
        if ( director.isPreparing() )
        {
            if ( input.wasActionTriggered( _gearAction ) )
                director.cycleGear();
            if ( input.wasActionTriggered( _startAction ) )
                director.depart();
            return;
        }
        RuinTrialCommand command;
        command._move        = input.getVector2D( _moveAction ).clampedToLength( 1.0f );
        command._bAttack     = input.wasActionTriggered( _attackAction );
        command._bRoll       = input.wasActionTriggered( _rollAction );
        command._bJump       = input.wasActionTriggered( _jumpAction );
        command._bGuardPress = input.wasActionPressed( _guardAction );
        command._bGuardHeld  = input.isActionDown( _guardAction );
        command._bMount      = input.wasActionTriggered( _mountAction );
        command._bInteract   = input.wasActionTriggered( _interactAction );
        command._bStance     = input.wasActionTriggered( _stanceAction );
        command._bTransform  = input.wasActionTriggered( _transformAction );
        command._bClone      = input.wasActionTriggered( _cloneAction );
        command._bImmobilize = input.wasActionTriggered( _immobilizeAction );
        command._bStandoff   = input.wasActionTriggered( _standoffAction );
        command._bMessage    = input.wasActionTriggered( _messageAction );
        command._bPhrase     = input.wasActionTriggered( _phraseAction );
        command._bWord       = input.wasActionTriggered( _wordAction );
        command._bFlask      = input.wasActionTriggered( _flaskAction );
        director.setCommand( command );
    }

    void RuinTrialViewComponent::showTrial( GameObjectManager& manager, const RuinTrialGameModeComponent& director )
    {
        if ( director.isEncounterOpen() == false )
            return;
        const RuinTrialEncounter& encounter = director.getEncounter();
        const auto                place     = []( const float2& point, float32 height )
        {
            return AbsolutePosition{
                float3{ point._x, height, point._y }
            };
        };
        const auto showFighter = [&]( const float2& point, float32 height, float32 scale, const SRGBColor& color )
        { (void)_fighterViews.show( manager, _fighterPrefab, place( point, height ), float3{ scale, scale, scale }, 0.0f, color ); };
        const auto showBlock = [&]( const float2& point, float32 height, const float3& scale, const SRGBColor& color )
        { (void)_blockViews.show( manager, _blockPrefab, place( point, height ), scale, 0.0f, color ); };

        const float32 lift = encounter.isClimbing() ? kClimbLift : ( encounter.isMounted() ? kMountLift : encounter.getJumpHeight() );
        showFighter( encounter.getPosition(), lift, encounter.isTransformed() ? kBossScale * 0.5f : 1.0f, _playerColor );
        if ( encounter.isMounted() )
            showBlock( encounter.getPosition(), 0.0f, float3{ 1.0f, kMountLift, 2.0f }, _playerColor );

        for ( const RuinTrialFoeState& foe : encounter.getFoes() )
        {
            if ( foe._bActive && foe._health.isAlive() )
                showFighter( foe._position, 0.0f, 1.0f, foe._flee.isActive() ? _fleeColor : _foeColor );
        }
        for ( const RuinTrialPhantom& phantom : encounter.getPhantoms() )
        {
            showFighter( phantom._position, 0.0f, 1.0f, _phantomColor );
        }
        if ( encounter.getBossHealth().isAlive() )
        {
            const float32 height = encounter.getBossHealth().isPoiseBroken() ? kBossScale * 0.5f : kBossScale;
            showBlock( encounter.getBossPosition(), 0.0f, float3{ kBossScale, height, kBossScale }, _bossColor );
        }
        for ( const RuinTrialMessage& message : encounter.getMessages() )
        {
            showBlock( message._position, 0.0f, float3{ kMarkerScale, kFlatHeight, kMarkerScale }, _messageColor );
        }
        if ( encounter.hasStain() )
        {
            showBlock( encounter.getStainPosition(), 0.0f, float3{ 1.0f, kFlatHeight, 1.0f }, _stainColor );
            for ( const float2& point : encounter.getGhostTrail() )
            {
                showBlock( point, 0.0f, float3{ kMarkerScale * 0.5f, kFlatHeight, kMarkerScale * 0.5f }, _stainColor );
            }
        }
        // 바람 길 안내: 다음 목표 쪽으로 늘어선 줄기
        const float2 wind = encounter.computeWind();
        for ( int32 index = 1; index <= kWindBlocks; ++index )
        {
            showBlock( encounter.getPosition() + wind * ( kWindSpacing * static_cast<float32>( index ) ), 1.0f, float3{ kFlatHeight, kFlatHeight, kFlatHeight }, _windColor );
        }
    }

    void RuinTrialViewComponent::updateHUD( const RuinTrialGameModeComponent& director )
    {
        const RuinTrialCatalog* const pCatalog = director.findCatalog();
        RunHUDViewModel&              hud      = ensureHUDViewModel<RunHUDViewModel>();
        if ( director.isPreparing() )
        {
            const RuinTrialGearDef& gear = pCatalog->getGear()[static_cast<size_t>( director.getGear() )];
            const RuinTrialLoadDef& load = pCatalog->findLoad( gear._weight / pCatalog->getRules()._capacity );
            // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다.
            const string line = SW_LOCALIZED_MESSAGE( "RuinTrial", "PrepareGear" ).addKey( "gear", gear._name.c_str() ).addKey( "load", load._name.c_str() ).str();
            hud.setLines( string{ SW_LOCKEYREF( "RuinTrial", "PrepareTitle" ) }, line, string{} );
            return;
        }
        const RuinTrialEncounter& encounter = director.getEncounter();
        const string              status    = SW_LOCALIZED_MESSAGE( "RuinTrial", "Status" )
                                                  .addInteger( "health", static_cast<int32>( encounter.getPlayerHealth().getHealth() ) )
                                                  .addInteger( "stamina", static_cast<int32>( encounter.getStamina().getValue() ) )
                                                  .addInteger( "focus", static_cast<int32>( encounter.getFocus() ) )
                                                  .addInteger( "ash", encounter.getAsh() )
                                                  .str();
        const string              supply    = SW_LOCALIZED_MESSAGE( "RuinTrial", "Supply" )
                                                  .addKey( "stance", pCatalog->getStances()[static_cast<size_t>( encounter.getStance() )]._name.c_str() )
                                                  .addInteger( "flasks", encounter.getFlasks() )
                                                  .addKey( "phrase", pCatalog->getPhrases()[static_cast<size_t>( encounter.getPhrase() )]._text.c_str() )
                                                  .addKey( "word", pCatalog->getWords()[static_cast<size_t>( encounter.getWord() )]._text.c_str() )
                                                  .str();
        hud.setLines( status, supply, string{ findCueText( encounter ) } );
    }
} // namespace sw

#include "RuinTrialViewComponent.cpp.gen.inl"
