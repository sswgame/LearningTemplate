#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/Component/AsymmetricHorrorGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AsymmetricHorrorGameModeComponent;
    class AsymmetricHorrorHUDViewModel;
    class GameObjectManager;

    /**
     * @class AsymmetricHorrorHUDViewModel
     * @brief 비대칭 공포 HUD 의 뷰모델입니다. `AsymmetricHorrorViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서의 번역 키다 — 여기는 수와 보임만 든다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 된다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Asymmetric Horror HUD View Model" )
    class AsymmetricHorrorHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Remaining Generators" )
        int32 _remainingGenerators{ 0 }; ///< 전원까지 남은 발전기 수입니다
        PROPERTY( DisplayName = "Activity Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _activityRatio{ 0.0f }; ///< 생존자 0 이 하고 있는 일의 진행입니다. 하는 일이 없으면 0 입니다
        PROPERTY( DisplayName = "Heartbeat", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _heartbeat{ 0.0f }; ///< 심장 소리 세기입니다
        PROPERTY( DisplayName = "Skill Check Visibility" )
        WidgetVisibility _skillCheckVisibility{ WidgetVisibility::Collapsed }; ///< 스킬 체크가 떴으면 안내를 보입니다
    };

    /**
     * @class AsymmetricHorrorViewComponent
     * @brief 입력 맵 액션을 프레임마다 디렉터 명령으로 넘기고 판을 그리며 HUD 를 채웁니다.
     */
    REFLECT( Category = "AsymmetricHorror", DisplayName = "Asymmetric Horror Avatar",
             Tooltip = "Client side of an asymmetric horror match: sends commands to the Asymmetric Horror Game Mode on the same object, draws the game and fills the HUD" )
    class AsymmetricHorrorViewComponent : public GameModeViewComponent
    {
    private:
        // 표식의 크기(m)입니다.
        static constexpr float3 kGeneratorSize = float3( 1.2f, 1.0f, 0.8f );
        static constexpr float3 kGateSize      = float3( 2.4f, 2.4f, 0.3f );
        static constexpr float3 kHookSize      = float3( 0.2f, 2.2f, 0.2f );
        static constexpr float3 kPalletSize    = float3( 0.3f, 1.6f, 0.8f );
        static constexpr float3 kDroppedSize   = float3( 1.6f, 0.2f, 0.8f );
        static constexpr float3 kWindowSize    = float3( 1.6f, 0.9f, 0.2f );
        static constexpr float3 kLockerSize    = float3( 0.8f, 1.9f, 0.6f );
        static constexpr float3 kHatchSize     = float3( 1.0f, 0.1f, 1.0f );
        static constexpr float3 kBodySize      = float3( 0.6f, 1.7f, 0.6f );
        static constexpr float3 kDownSize      = float3( 0.6f, 0.4f, 1.4f );
        static constexpr float3 kKillerSize    = float3( 0.8f, 2.1f, 0.8f );

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit AsymmetricHorrorViewComponent( GameObject& owner );
        ~AsymmetricHorrorViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 판을 그리며 HUD 를 채웁니다. */
        void updateAvatar( GameObjectManager& manager, AsymmetricHorrorGameModeComponent& director );
        /** @brief 입력 맵을 읽어 디렉터 명령으로 넘깁니다. */
        void submitInput( const GameModeInput& input, AsymmetricHorrorGameModeComponent& director ) const;
        /** @brief 판을 표식으로 그립니다. */
        void drawGame( GameObjectManager& manager, const AsymmetricHorrorGameModeComponent& director );
        /** @brief HUD 값을 채웁니다. */
        static void fillHUD( AsymmetricHorrorHUDViewModel& outViewModel, const AsymmetricHorrorGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that walks a survivor (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action", Tooltip = "InputMap action: press to repair, open, rescue, heal or answer a skill check, hold to struggle (required)" )
        hashed_string _useAction{};
        PROPERTY( Required, Category = "Look", DisplayName = "Marker Prefab", Tooltip = "Prefab with one mesh, spawned for everything the view shows" )
        AssetRef<PrefabAsset> _markerPrefab{};
        PROPERTY( Required, Category = "Look", DisplayName = "Idle Generator Color" )
        SRGBColor _idleGeneratorColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Done Generator Color" )
        SRGBColor _doneGeneratorColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Closed Gate Color" )
        SRGBColor _closedGateColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Powered Gate Color" )
        SRGBColor _poweredGateColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Open Gate Color" )
        SRGBColor _openGateColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Hook Color" )
        SRGBColor _hookColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Prop Color" )
        SRGBColor _propColor{}; ///< 판자 · 창틀 · 사물함
        PROPERTY( Required, Category = "Look", DisplayName = "Open Hatch Color" )
        SRGBColor _openHatchColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Healthy Color" )
        SRGBColor _healthyColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Injured Color" )
        SRGBColor _injuredColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Down Color" )
        SRGBColor _downColor{}; ///< 빈사 · 들림 · 걸림
        PROPERTY( Required, Category = "Look", DisplayName = "Killer Color" )
        SRGBColor _killerColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Ability Color" )
        SRGBColor _abilityColor{}; ///< 능력을 쓰는 살인마

        PROPERTY( NoSave )
        PrefabViewPool _markers;
    };

    AsymmetricHorrorViewComponent::AsymmetricHorrorViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&AsymmetricHorrorViewComponent::updateAvatar, &AsymmetricHorrorViewComponent::submitInput>( GameModeInputUser::EachLocal ) )
        , _markers{ *this }
    {
    }

    AsymmetricHorrorViewComponent::~AsymmetricHorrorViewComponent() = default;

    void AsymmetricHorrorViewComponent::updateAvatar( GameObjectManager& manager, AsymmetricHorrorGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &AsymmetricHorrorViewComponent::drawGame, manager, director );
        fillHUD( ensureHUDViewModel<AsymmetricHorrorHUDViewModel>(), director );
    }

    void AsymmetricHorrorViewComponent::submitInput( const GameModeInput& input, AsymmetricHorrorGameModeComponent& director ) const
    {
        const int32 survivor = static_cast<int32>( input.getLocalUser() ); // 로컬 사용자 n 이 생존자 n 을 잡는다
        if ( input.isUserPresent() == false )
        {
            director.releaseSurvivor( survivor );
            return;
        }
        AsymmetricHorrorCommand command;
        command._move          = input.getVector2D( _moveAction );
        command._bUseTriggered = input.wasActionTriggered( _useAction ) ? SW_TRUE : SW_FALSE;
        command._bUseHeld      = input.isActionDown( _useAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitSurvivorInput( survivor, command ); // 생존자보다 많은 사용자의 입력은 쓸 곳이 없다
    }

    void AsymmetricHorrorViewComponent::drawGame( GameObjectManager& manager, const AsymmetricHorrorGameModeComponent& director )
    {
        using Director                         = AsymmetricHorrorGameModeComponent;
        const AsymmetricHorrorMatch&     match = director.getMatch();
        const AsymmetricHorrorMapLayout& stage = director.getStage();
        for ( int32 index = 0; index < match.getGeneratorCount(); ++index )
        {
            const AsymmetricHorrorMatch::GeneratorState& generator = *match.findGenerator( index );
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( generator._position ), kGeneratorSize,
                                   generator._progress.isCompleted() ? _doneGeneratorColor : _idleGeneratorColor );
        }
        for ( int32 index = 0; index < match.getGateCount(); ++index )
        {
            const AsymmetricHorrorMatch::Gate& gate   = *match.findGate( index );
            const SRGBColor&                   closed = match.isEveryGatePowered() ? _poweredGateColor : _closedGateColor;
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( gate._position ), kGateSize, gate._progress.isCompleted() ? _openGateColor : closed );
        }
        for ( const float3& hook : stage._listHook )
        {
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( hook ), kHookSize, _hookColor );
        }
        for ( size_t index = 0; index < stage._listPallet.size(); ++index )
        {
            const PalletState state = match.getPalletState( static_cast<int32>( index ) );
            if ( state != PalletState::Broken )
            {
                _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( stage._listPallet[index] ), state == PalletState::Upright ? kPalletSize : kDroppedSize,
                                       _propColor );
            }
        }
        for ( const float3& window : stage._listWindow )
        {
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( window ), kWindowSize, _propColor );
        }
        for ( const float3& locker : stage._listLocker )
        {
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( locker ), kLockerSize, _propColor );
        }
        if ( match.isHatchOpen() )
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( stage._hatch ), kHatchSize, _openHatchColor );
        for ( int32 index = 0; index < match.getSurvivorCount(); ++index )
        {
            const AsymmetricHorrorSurvivor& survivor = *match.findSurvivor( index );
            if ( survivor.isStanding() == false || survivor._activity == SurvivorActivity::InLocker )
                continue;
            const bool       bUpright = survivor._state == SurvivorState::Healthy || survivor._state == SurvivorState::Injured;
            const SRGBColor& upright  = survivor._state == SurvivorState::Healthy ? _healthyColor : _injuredColor;
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( survivor._position ), bUpright ? kBodySize : kDownSize, bUpright ? upright : _downColor );
        }
        _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( match.getKiller()._position ), kKillerSize,
                               match.getKiller()._abilityRemaining.isActive() ? _abilityColor : _killerColor );
    }

    void AsymmetricHorrorViewComponent::fillHUD( AsymmetricHorrorHUDViewModel& outViewModel, const AsymmetricHorrorGameModeComponent& director )
    {
        constexpr int32                  kPlayer   = 0; // 이 화면의 HUD 는 생존자 0 을 보인다
        const AsymmetricHorrorMatch&     match     = director.getMatch();
        const InteractionProgress* const pProgress = match.findActivityProgress( kPlayer );
        const bool                       bCheck    = pProgress != nullptr && pProgress->hasPendingSkillCheck() && pProgress->getSkillCheckParticipant() == static_cast<uint32>( kPlayer );
        outViewModel.set( outViewModel._remainingGenerators, director.countRemainingGenerators() );
        outViewModel.setRatio( outViewModel._activityRatio, pProgress != nullptr ? pProgress->getProgress() : 0.0f );
        outViewModel.setRatio( outViewModel._heartbeat, match.computeHeartbeat( kPlayer ) );
        outViewModel.setShown( outViewModel._skillCheckVisibility, bCheck );
    }
} // namespace sw

#include "AsymmetricHorrorViewComponent.cpp.gen.inl"
