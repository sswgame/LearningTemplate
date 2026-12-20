#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Input/Map/GameInputView.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewBatch.h"
#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Client/ConquestHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Component/ConquestGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/ConquestCatalog.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ConquestGameModeComponent;
    class ConquestHUDViewModel;
    class GameObjectManager;

    /**
     * @class ConquestViewComponent
     * @brief `Move` 축의 좌우는 지휘관 이동, 따르기 · 대기 · 돌격 액션은 부대 명령, 건설 액션은 지휘관 곁 거점의 건물 짓기, 훈련 액션은 병사 훈련, 일꾼 더하기 · 빼기 액션은 시작 건물의 일꾼 배정으로 디렉터에 넘깁니다.
     */
    REFLECT( Category = "SideScrollConquest", DisplayName = "Conquest View", Tooltip = "Client side of a side scroll conquest: commands from input, shows sites, soldiers and the commander and fills the HUD" )
    class ConquestViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kSiteDepth    = 4.0f;  ///< 거점 땅의 깊이(m)
        static constexpr float32 kSiteHeight   = 0.1f;  ///< 거점 땅의 높이(m)
        static constexpr float32 kWallHeight   = 2.5f;  ///< 성한 성벽의 높이(m) — 남은 비율만큼 낮아진다
        static constexpr float32 kGateHeight   = 1.6f;  ///< 성한 성문의 높이(m)
        static constexpr float32 kWallWidth    = 0.5f;  ///< 성벽의 두께(m)
        static constexpr float32 kGateWidth    = 0.8f;  ///< 성문의 두께(m)
        static constexpr float32 kWallZ        = 1.0f;  ///< 성벽을 전선 뒤로 물리는 거리(m)
        static constexpr float32 kSoldierZStep = 0.35f; ///< 병사를 앞뒤로 흩는 간격(m)
        static constexpr int32   kSoldierRows  = 3;     ///< 병사를 흩는 줄 수
        static constexpr int32   kWorkerStep   = 1;     ///< 일꾼 액션 한 번에 더하거나 빼는 수

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        ConquestViewComponent();
        ~ConquestViewComponent() override;

    protected:
        /** @brief 플레이가 끝날 때 세운 모습을 지우고 HUD 에서 뷰모델을 뗍니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 모습과 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, ConquestGameModeComponent& director );
        /** @brief 이번 프레임의 지휘 명령을 디렉터에 냅니다. */
        void submitInput( const GameModeInput& input, ConquestGameModeComponent& director ) const;
        /** @brief 거점 · 병사 · 지휘관을 지금 자리에 보입니다. */
        void showWorld( GameObjectManager& manager, const ConquestGameModeComponent& director );
        /** @brief HUD 뷰모델을 채웁니다. HUD 가 없는 씬이면 값만 듭니다. */
        void updateHUD( const ConquestGameModeComponent& director );
        /** @brief 팀 번호(`kNoTeam` 은 중립)의 색입니다. */
        const SRGBColor& findTeamColor( int32 team ) const;

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: left/right moves the commander (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Follow Action", Tooltip = "InputMap action that orders the squad to follow (required)" )
        hashed_string _followAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Hold Action", Tooltip = "InputMap action that orders the squad to hold (required)" )
        hashed_string _holdAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Charge Action", Tooltip = "InputMap action that orders the squad to charge (required)" )
        hashed_string _chargeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Train Action", Tooltip = "InputMap action that trains one soldier (required)" )
        hashed_string _trainAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Build Action", Tooltip = "InputMap action that builds on the player site nearest the commander (required)" )
        hashed_string _buildAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Add Worker Action", Tooltip = "InputMap action that puts one more worker on the start building (required)" )
        hashed_string _addWorkerAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Remove Worker Action", Tooltip = "InputMap action that takes one worker off the start building (required)" )
        hashed_string _removeWorkerAction{};
        PROPERTY( Category = "View", DisplayName = "Site Prefab", Required, Tooltip = "Unit piece used for sites, gates and walls" )
        AssetRef<PrefabAsset> _sitePrefab{};
        PROPERTY( Category = "View", DisplayName = "Soldier Prefab", Required )
        AssetRef<PrefabAsset> _soldierPrefab{};
        PROPERTY( Category = "View", DisplayName = "Commander Prefab", Required )
        AssetRef<PrefabAsset> _commanderPrefab{};
        PROPERTY( Category = "View", DisplayName = "Shown Resource", Tooltip = "Resource id the HUD counts" )
        hashed_string _shownResource{};
        PROPERTY( Required, Category = "View", DisplayName = "Neutral Color", Tooltip = "Colour of sites no team holds" )
        SRGBColor _neutralColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Player Color", Tooltip = "Colour of player sites, soldiers and the commander" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Enemy Color", Tooltip = "Colour of enemy sites and soldiers" )
        SRGBColor _enemyColor{};

        PROPERTY( Transient )
        PrefabViewBatch _siteViews;
        PROPERTY( Transient )
        PrefabViewBatch _soldierViews;
        PROPERTY( Transient )
        PrefabViewBatch _commanderViews;
        PROPERTY( Transient )
        unique_ptr<ConquestHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다)
    };

    ConquestViewComponent::ConquestViewComponent()
        : GameModeViewComponent( GameModeViewBinding::of<&ConquestViewComponent::updateView, &ConquestViewComponent::submitInput>() )
        , _siteViews{}
        , _soldierViews{}
        , _commanderViews{}
        , _hudViewModel{ nullptr }
    {
    }

    ConquestViewComponent::~ConquestViewComponent() = default;

    void ConquestViewComponent::destroyViews( GameObjectManager& manager )
    {
        _siteViews.destroyAll( manager );
        _soldierViews.destroyAll( manager );
        _commanderViews.destroyAll( manager );
        _hudViewModel.reset(); // 지워지는 뷰모델은 HUD 가 스스로 뗀다
    }

    void ConquestViewComponent::updateView( GameObjectManager& manager, ConquestGameModeComponent& director )
    {
        dispatchInput( manager, director );
        showWorld( manager, director );
        updateHUD( director );
    }

    void ConquestViewComponent::submitInput( const GameModeInput& input, ConquestGameModeComponent& director ) const
    {
        // 받는지는 부른 쪽이 보았다(`isAwaitingCommand`). 훈련을 거절한 까닭은 디렉터가 남긴다.
        (void)director.submitCommanderMove( input.getVector2D( _moveAction )._x );
        if ( input.wasActionTriggered( _followAction ) )
            (void)director.submitOrder( ConquestOrder::Follow );
        if ( input.wasActionTriggered( _holdAction ) )
            (void)director.submitOrder( ConquestOrder::Hold );
        if ( input.wasActionTriggered( _chargeAction ) )
            (void)director.submitOrder( ConquestOrder::Charge );
        if ( input.wasActionTriggered( _buildAction ) )
            (void)director.submitBuild();
        if ( input.wasActionTriggered( _trainAction ) )
            (void)director.submitTrain();
        if ( input.wasActionTriggered( _addWorkerAction ) )
            (void)director.submitAssignWorkers( kWorkerStep );
        if ( input.wasActionTriggered( _removeWorkerAction ) )
            (void)director.submitAssignWorkers( -kWorkerStep );
    }

    void ConquestViewComponent::showWorld( GameObjectManager& manager, const ConquestGameModeComponent& director )
    {
        const ConquestSimulation& world = director.getWorld();
        _siteViews.begin();
        for ( const ConquestSite& site : world.getSites() )
        {
            const ConquestSiteDef& def    = *site._pDef;
            const SRGBColor&       color  = findTeamColor( site._owner );
            const AbsolutePosition center = ConquestGameModeComponent::makePosition( def._x );
            (void)_siteViews.show( manager, _sitePrefab, center + float3{ 0.0f, -kSiteHeight * 0.5f, 0.0f }, float3{ def._captureRadius * 2.0f, kSiteHeight, kSiteDepth }, 0.0f,
                                   color );
            const float32 wallHeight = def._wallHealth > 0.0f ? kWallHeight * site._wallHealth / def._wallHealth : 0.0f;
            if ( wallHeight > 0.0f )
                (void)_siteViews.show( manager, _sitePrefab, center + float3{ 0.0f, wallHeight * 0.5f, kWallZ }, float3{ kWallWidth, wallHeight, kSiteDepth }, 0.0f, color );
            const float32 gateHeight = def._gateHealth > 0.0f ? kGateHeight * site._gateHealth / def._gateHealth : 0.0f;
            if ( gateHeight > 0.0f )
                (void)_siteViews.show( manager, _sitePrefab, center + float3{ -def._captureRadius, gateHeight * 0.5f, 0.0f }, float3{ kGateWidth, gateHeight, kSiteDepth }, 0.0f, color );
        }
        _siteViews.end( manager );

        const float3 unitScale{ 1.0f, 1.0f, 1.0f };
        _soldierViews.begin();
        for ( const ConquestUnit& unit : world.getUnits() )
        {
            const int32   row           = static_cast<int32>( unit._unitID % static_cast<uint32>( kSoldierRows ) );
            const int32   rowFromCenter = row - kSoldierRows / 2;
            const float32 z             = static_cast<float32>( rowFromCenter ) * kSoldierZStep;
            (void)_soldierViews.show( manager, _soldierPrefab, ConquestGameModeComponent::makePosition( unit._x ) + float3{ 0.0f, 0.0f, z }, unitScale, 0.0f, findTeamColor( unit._team ) );
        }
        _soldierViews.end( manager );

        _commanderViews.begin();
        if ( world.getCommander()._bAlive == SW_TRUE )
            (void)_commanderViews.show( manager, _commanderPrefab, ConquestGameModeComponent::makePosition( director.getCommanderX() ), unitScale, 0.0f, _playerColor );
        _commanderViews.end( manager );
    }

    const SRGBColor& ConquestViewComponent::findTeamColor( int32 team ) const
    {
        if ( team == kConquestPlayerTeam )
            return _playerColor;
        return team == kConquestEnemyTeam ? _enemyColor : _neutralColor;
    }

    void ConquestViewComponent::updateHUD( const ConquestGameModeComponent& director )
    {
        GameObject* const pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        (void)ensureHUDViewModel( _hudViewModel );
        const ConquestSimulation& world     = director.getWorld();
        const float32             maxHealth = director.findCatalog()->getRules()._commanderHealth; // 열린 판은 카탈로그가 있다. 바닥은 카탈로그의 Min
        _hudViewModel->setTerritory( director.getTerritory() );
        _hudViewModel->setSiteCount( static_cast<int32>( world.getSites().size() ) );
        _hudViewModel->setSquad( director.getSquadSize() );
        _hudViewModel->setPopulation( world.computePopulation() );
        _hudViewModel->setPopulationCap( world.computePopulationCap() );
        _hudViewModel->setResource( _shownResource.empty() ? 0 : world.getResource( _shownResource ) );
        _hudViewModel->setHealthRatio( world.getCommander()._health / maxHealth );
        _hudViewModel->setResult( director.getMatchResult() );
    }
} // namespace sw

#include "ConquestViewComponent.cpp.gen.inl"
