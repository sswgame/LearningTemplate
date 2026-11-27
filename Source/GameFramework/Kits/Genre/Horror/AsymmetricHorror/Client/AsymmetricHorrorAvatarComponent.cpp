#include "pch.h"

#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Input/Map/CommonInputActions.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/Client/View/GameModeViewComponent.h"
#include "GameFramework/Client/View/PrefabViewBatch.h"
#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Kits/Genre/Horror/AsymmetricHorror/Client/AsymmetricHorrorHUDViewModel.h"
#include "GameFramework/Kits/Genre/Horror/AsymmetricHorror/Component/AsymmetricHorrorGameModeComponent.h"
#include "GameFramework/Runtime/Foundation/Presentation/IHUDViewModelBinder.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    class AsymmetricHorrorGameModeComponent;
    class AsymmetricHorrorHUDViewModel;
    class GameObjectManager;

    /**
     * @class AsymmetricHorrorAvatarComponent
     * @brief 입력 맵 액션을 프레임마다 디렉터 명령으로 넘기고 판을 그리며 HUD 를 채웁니다.
     */
    REFLECT( Category = "AsymmetricHorror", DisplayName = "Asymmetric Horror Avatar",
             Tooltip = "Client side of an asymmetric horror match: sends commands to the Asymmetric Horror Game Mode on the same object, draws the game and fills the HUD" )
    class AsymmetricHorrorAvatarComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        AsymmetricHorrorAvatarComponent();
        virtual ~AsymmetricHorrorAvatarComponent() override;

        /** @brief 세운 표식을 지웁니다. */
        void onEndPlay() override;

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
        hashed_string _moveAction;
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action", Tooltip = "InputMap action: press to repair, open, rescue, heal or answer a skill check, hold to struggle (required)" )
        hashed_string _useAction;
        PROPERTY( Required, Category = "Look", DisplayName = "Marker Prefab", Tooltip = "Prefab with one mesh, spawned for everything the view shows" )
        AssetRef<PrefabAsset> _markerPrefab;
        PROPERTY( Required, Category = "Look", DisplayName = "Idle Generator Color", Meta = "Color" )
        float4 _idleGeneratorColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Done Generator Color", Meta = "Color" )
        float4 _doneGeneratorColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Closed Gate Color", Meta = "Color" )
        float4 _closedGateColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Powered Gate Color", Meta = "Color" )
        float4 _poweredGateColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Open Gate Color", Meta = "Color" )
        float4 _openGateColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Hook Color", Meta = "Color" )
        float4 _hookColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Prop Color", Meta = "Color" )
        float4 _propColor; ///< 판자 · 창틀 · 사물함
        PROPERTY( Required, Category = "Look", DisplayName = "Open Hatch Color", Meta = "Color" )
        float4 _openHatchColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Healthy Color", Meta = "Color" )
        float4 _healthyColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Injured Color", Meta = "Color" )
        float4 _injuredColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Down Color", Meta = "Color" )
        float4 _downColor; ///< 빈사 · 들림 · 걸림
        PROPERTY( Required, Category = "Look", DisplayName = "Killer Color", Meta = "Color" )
        float4 _killerColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Ability Color", Meta = "Color" )
        float4 _abilityColor; ///< 능력을 쓰는 살인마

        SW_TRANSIENT PrefabViewBatch _markers;
        SW_TRANSIENT unique_ptr<AsymmetricHorrorHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다 — 먼저 지워지면 HUD 가 스스로 뗀다)
    };

    namespace
    {
        /** @brief 표식의 크기(m)입니다. */
        struct AsymmetricHorrorAvatarComponentInternal
        {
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
        };
    } // namespace

    AsymmetricHorrorAvatarComponent::AsymmetricHorrorAvatarComponent()
        : GameModeViewComponent( GameModeViewBinding::of<&AsymmetricHorrorAvatarComponent::updateAvatar, &AsymmetricHorrorAvatarComponent::submitInput>( GameModeInputUser::EachLocal ) )
        , _moveAction{ CommonInputActions::kMove }
        , _useAction{}
        , _markerPrefab{}
        , _idleGeneratorColor{}
        , _doneGeneratorColor{}
        , _closedGateColor{}
        , _poweredGateColor{}
        , _openGateColor{}
        , _hookColor{}
        , _propColor{}
        , _openHatchColor{}
        , _healthyColor{}
        , _injuredColor{}
        , _downColor{}
        , _killerColor{}
        , _abilityColor{}
        , _markers{}
        , _hudViewModel{}
    {
        setCanEverTick( true );
    }

    AsymmetricHorrorAvatarComponent::~AsymmetricHorrorAvatarComponent() = default;

    void AsymmetricHorrorAvatarComponent::onEndPlay()
    {
        GameObject* const        pOwner   = getOwner();
        GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager != nullptr )
            _markers.destroyAll( *pManager );
        GameModeViewComponent::onEndPlay();
    }

    void AsymmetricHorrorAvatarComponent::updateAvatar( GameObjectManager& manager, AsymmetricHorrorGameModeComponent& director )
    {
        GameObject* const pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        dispatchInput( manager, director );
        _markers.begin();
        drawGame( manager, director );
        _markers.end( manager );
        if ( _hudViewModel == nullptr )
            _hudViewModel = make_unique<AsymmetricHorrorHUDViewModel>();
        // 같은 뷰모델이면 거는 일은 아무것도 하지 않는다. HUD 가 없는 씬이면 값만 들고 보일 곳이 없다.
        if ( IHUDViewModelBinder* const pBinder = game::findSubsystem<IHUDViewModelBinder>() )
            (void)pBinder->bindHUDViewModel( *pOwner, _hudViewModel.get() );
        fillHUD( *_hudViewModel, director );
    }

    void AsymmetricHorrorAvatarComponent::submitInput( const GameModeInput& input, AsymmetricHorrorGameModeComponent& director ) const
    {
        const uint32            user = input.getLocalUser(); // 로컬 사용자 n 이 생존자 n 을 잡는다
        AsymmetricHorrorCommand command;
        command._move          = input.getVector2D( _moveAction );
        command._bUseTriggered = input.wasActionTriggered( _useAction ) ? SW_TRUE : SW_FALSE;
        command._bUseHeld      = input.isActionDown( _useAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitSurvivorInput( static_cast<int32>( user ), command ); // 생존자보다 많은 사용자의 입력은 쓸 곳이 없다
    }

    void AsymmetricHorrorAvatarComponent::drawGame( GameObjectManager& manager, const AsymmetricHorrorGameModeComponent& director )
    {
        using Internal                     = AsymmetricHorrorAvatarComponentInternal;
        using Director                     = AsymmetricHorrorGameModeComponent;
        const AsymmetricHorrorMatch& match = director.getMatch();
        const AsymmetricHorrorStage& stage = director.getStage();
        for ( int32 index = 0; index < match.getGeneratorCount(); ++index )
        {
            const AsymmetricHorrorGenerator& generator = *match.findGenerator( index );
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( generator._position ), Internal::kGeneratorSize,
                                   generator._progress.isCompleted() ? _doneGeneratorColor : _idleGeneratorColor );
        }
        for ( int32 index = 0; index < match.getGateCount(); ++index )
        {
            const AsymmetricHorrorGate& gate   = *match.findGate( index );
            const float4&               closed = match.areGatesPowered() ? _poweredGateColor : _closedGateColor;
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( gate._position ), Internal::kGateSize, gate._progress.isCompleted() ? _openGateColor : closed );
        }
        for ( const float3& hook : stage._listHook )
        {
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( hook ), Internal::kHookSize, _hookColor );
        }
        for ( size_t index = 0; index < stage._listPallet.size(); ++index )
        {
            const PalletState state = match.getPalletState( static_cast<int32>( index ) );
            if ( state != PalletState::Broken )
                _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( stage._listPallet[index] ), state == PalletState::Upright ? Internal::kPalletSize : Internal::kDroppedSize,
                                       _propColor );
        }
        for ( const float3& window : stage._listWindow )
        {
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( window ), Internal::kWindowSize, _propColor );
        }
        for ( const float3& locker : stage._listLocker )
        {
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( locker ), Internal::kLockerSize, _propColor );
        }
        if ( match.isHatchOpen() )
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( stage._hatch ), Internal::kHatchSize, _openHatchColor );
        for ( int32 index = 0; index < match.getSurvivorCount(); ++index )
        {
            const AsymmetricHorrorSurvivor& survivor = *match.findSurvivor( index );
            if ( survivor.isStanding() == false || survivor._activity == SurvivorActivity::InLocker )
                continue;
            const bool    bUpright = survivor._state == SurvivorState::Healthy || survivor._state == SurvivorState::Injured;
            const float4& upright  = survivor._state == SurvivorState::Healthy ? _healthyColor : _injuredColor;
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( survivor._position ), bUpright ? Internal::kBodySize : Internal::kDownSize, bUpright ? upright : _downColor );
        }
        _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( match.getKiller()._position ), Internal::kKillerSize,
                               match.getKiller()._abilityRemaining.isActive() ? _abilityColor : _killerColor );
    }

    void AsymmetricHorrorAvatarComponent::fillHUD( AsymmetricHorrorHUDViewModel& outViewModel, const AsymmetricHorrorGameModeComponent& director )
    {
        constexpr int32                  kPlayer   = 0; // 이 화면의 HUD 는 생존자 0 을 보인다
        const AsymmetricHorrorMatch&     match     = director.getMatch();
        const InteractionProgress* const pProgress = match.findActivityProgress( kPlayer );
        const bool                       bCheck    = pProgress != nullptr && pProgress->hasPendingSkillCheck() && pProgress->getSkillCheckActor() == static_cast<uint32>( kPlayer );
        const AsymmetricHorrorResult     result    = director.getMatchResult();
        outViewModel.setRemainingGenerators( director.countRemainingGenerators() );
        outViewModel.setActivityRatio( pProgress != nullptr ? pProgress->getProgress() : 0.0f );
        outViewModel.setHeartbeat( match.computeHeartbeat( kPlayer ) );
        outViewModel.setSkillCheckShown( bCheck );
        outViewModel.setWinShown( result == AsymmetricHorrorResult::Win );
        outViewModel.setDrawShown( result == AsymmetricHorrorResult::Draw );
        outViewModel.setLoseShown( result == AsymmetricHorrorResult::Lose );
    }
} // namespace sw

#include "AsymmetricHorrorAvatarComponent.cpp.gen.inl"
