#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/VFX/VFXEffectPoolSubsystem.h"
#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/Survivors/Component/SurvivorsGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SurvivorsViewComponent
     * @brief 서바이버 한 판의 클라이언트 쪽입니다. 이동 · 고르기 입력을 디렉터에 내고, 적 · 보석은 같은 오브젝트의 인스턴스 메시(`Enemies` · `Gems`)로, 사람과 선택지는 프리팹으로 보입니다.
     * @details 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둔다.
     */
    REFLECT( Category = "Survivors", DisplayName = "Survivors View", Tooltip = "Client side of a survivor run: shows the swarm as instanced meshes and sends movement and picks to the director" )
    class SurvivorsViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kPickThreshold = 0.5f; ///< 축이 이보다 기울어야 한 자리 옮긴다
        static constexpr float32 kChoiceSpacing = 1.2f; ///< 선택지 사이 간격(m)
        static constexpr float32 kChoiceForward = 3.0f; ///< 사람 앞으로 선택지를 두는 거리(m)
        static constexpr float32 kPickedLift    = 0.5f; ///< 고른 선택지를 들어 올리는 높이(m)
        static constexpr float32 kEnemySize     = 0.5f; ///< 적 크기(m)
        static constexpr float32 kEliteSize     = 1.2f; ///< 정예 크기(m)
        static constexpr float32 kGemSize       = 0.2f; ///< 보석 크기(m)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit SurvivorsViewComponent( GameObject& owner );
        ~SurvivorsViewComponent() override;

        void onBeginPlay() override;

    protected:
        void destroyViews( GameObjectManager& manager ) override;

    private:
        void updateView( GameObjectManager& manager, SurvivorsGameModeComponent& director );
        void submitInput( const GameModeInput& input, SurvivorsGameModeComponent& director );
        void showRun( GameObjectManager& manager, const SurvivorsGameModeComponent& director );
        void showSwarm( const SurvivorsGameModeComponent& director );
        /** @brief 지난번 뒤로 주운 보석이 있으면 사람 자리에서 흡수 효과를 한 번 틉니다. 입자는 GPU 방출기가 돌리고 줍기 판정은 규칙(`SurvivorsRun::collectGems`)에 그대로 있다. */
        void playGemAbsorb( GameObjectManager& manager, const SurvivorsGameModeComponent& director );
        void updateHUD( const SurvivorsGameModeComponent& director );
        /** @brief 같은 오브젝트의 인스턴스 메시 @p pName 에 @p listInstance 를 @p capacity 개로 채워 냅니다. */
        void writeInstances( const utf8* pName, vector<InstancedMeshTransform>& listInstance, int32 capacity );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: moves the player, or steps the picked slot while choosing" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Confirm Action" )
        hashed_string _confirmAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Reroll Action" )
        hashed_string _rerollAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Banish Action" )
        hashed_string _banishAction{};
        PROPERTY( Category = "View", DisplayName = "Player Prefab", Required )
        AssetRef<PrefabAsset> _playerPrefab;
        PROPERTY( Category = "View", DisplayName = "Choice Prefab", Required )
        AssetRef<PrefabAsset> _choicePrefab;
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Choice Color" )
        SRGBColor _choiceColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Picked Color" )
        SRGBColor _pickedColor{};
        PROPERTY( Category = "View", DisplayName = "Gem Absorb Effect", Tooltip = "One-shot effect played at the player when gems are collected; empty for none" )
        AssetRef<VFXEffectDef> _gemAbsorbEffect;
        PROPERTY( Category = "View", DisplayName = "Gem Absorb Pool Size", Min = 1, Max = 64, Tooltip = "Copies of the absorb effect that play at once; the oldest restarts when all play" )
        uint32 _gemAbsorbPoolSize{ 8 };

        PROPERTY( Transient )
        PrefabViewPool _playerViews;
        PROPERTY( Transient )
        PrefabViewPool _choiceViews;
        PROPERTY( Transient, ReadOnly, Watch = "Survivors.SelectedSlot", Tooltip = "Picked slot (0 = leftmost)" )
        int32 _selectedSlot{ 0 };
        PROPERTY( Transient )
        AxisStepEdge _pickEdge;
        PROPERTY( Transient )
        int32 _seenCollectedGemCount{ 0 }; ///< 지난번에 본 `SurvivorsRun::getCollectedGemCount`
        PROPERTY( Transient, ReadOnly, Watch = "Survivors.GemAbsorbs", Tooltip = "Gem absorb effects the view has played" )
        int32 _gemAbsorbCount{ 0 };
    };

    SurvivorsViewComponent::SurvivorsViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&SurvivorsViewComponent::updateView, &SurvivorsViewComponent::submitInput>() )
        , _playerViews{}
        , _choiceViews{}
        , _pickEdge{}
    {
    }

    SurvivorsViewComponent::~SurvivorsViewComponent() = default;

    void SurvivorsViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _selectedSlot = 0;
        _pickEdge.reset();
    }

    void SurvivorsViewComponent::destroyViews( GameObjectManager& manager )
    {
        _playerViews.destroyAll( manager );
        _choiceViews.destroyAll( manager );
    }

    void SurvivorsViewComponent::updateView( GameObjectManager& manager, SurvivorsGameModeComponent& director )
    {
        if ( director.hasRun() == false )
            return;
        dispatchInput( manager, director );
        const int32 lastSlot = static_cast<int32>( director.getRun().getChoices().size() ) - 1;
        _selectedSlot        = MathUtil::clamp( _selectedSlot, 0, MathUtil::max( 0, lastSlot ) );
        drawFrame( std::tie( _playerViews, _choiceViews ), manager, &SurvivorsViewComponent::showRun, manager, director );
        showSwarm( director );
        playGemAbsorb( manager, director );
        updateHUD( director );
    }

    void SurvivorsViewComponent::playGemAbsorb( GameObjectManager& manager, const SurvivorsGameModeComponent& director )
    {
        const SurvivorsRun& run       = director.getRun();
        const int32         collected = run.getCollectedGemCount();
        // 줄어든 값(새 판 · 되감기)은 다시 맞추기만 한다.
        const bool bFresh      = collected > _seenCollectedGemCount;
        _seenCollectedGemCount = collected;
        if ( bFresh == false || _gemAbsorbEffect.empty() )
            return;
        const float2& player = run.getPlayerPosition();
        // 프레임에 몇 개를 주웠든 효과는 하나다 — 입자 수는 효과 데이터가 정한다. 전용 서버는 틀지 않는다.
        if ( manager.getSubsystem<VFXEffectPoolSubsystem>().play( _gemAbsorbEffect.getKey(), manager.getWorldOrigin().toLocal( AbsolutePosition::fromGround( player, kGemSize ) ), _gemAbsorbPoolSize ) )
            ++_gemAbsorbCount;
    }

    void SurvivorsViewComponent::updateHUD( const SurvivorsGameModeComponent& director )
    {
        RunHUDViewModel&    hud = ensureHUDViewModel<RunHUDViewModel>();
        const SurvivorsRun& run = director.getRun();
        // 글은 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다.
        const string status   = SW_LOCALIZED_MESSAGE( "Survivors", "Status" )
                                    .addInteger( "health", static_cast<int32>( run.getPlayerHP() ) )
                                    .addInteger( "maxHealth", static_cast<int32>( run.getPlayerMaxHP() ) )
                                    .addInteger( "level", run.getLevel() )
                                    .addInteger( "kills", run.getKillCount() )
                                    .addInteger( "gold", run.getGold() )
                                    .str();
        const bool   bPicking = run.getPhase() != SurvivorsPhase::Playing;
        hud.setLines( status, bPicking ? director.findSlotLabel( _selectedSlot ) : string{}, director.findDialogueLine() );
    }

    void SurvivorsViewComponent::submitInput( const GameModeInput& input, SurvivorsGameModeComponent& director )
    {
        const float2 move = input.getVector2D( _moveAction );
        if ( director.getRun().getPhase() == SurvivorsPhase::Playing )
        {
            director.setMoveInput( move.clampedToLength( 1.0f ) );
            return;
        }
        const int32 lastSlot = static_cast<int32>( director.getRun().getChoices().size() ) - 1;
        const int32 fresh    = _pickEdge.consume( move._x, kPickThreshold );
        _selectedSlot        = MathUtil::clamp( _selectedSlot + fresh, 0, MathUtil::max( 0, lastSlot ) );
        if ( input.wasActionTriggered( _confirmAction ) )
            (void)director.choose( _selectedSlot );
        if ( input.wasActionTriggered( _rerollAction ) )
            (void)director.reroll();
        if ( input.wasActionTriggered( _banishAction ) )
            (void)director.banish( _selectedSlot );
    }

    void SurvivorsViewComponent::showRun( GameObjectManager& manager, const SurvivorsGameModeComponent& director )
    {
        const SurvivorsRun& run    = director.getRun();
        const float2&       player = run.getPlayerPosition();
        (void)_playerViews.show( manager, _playerPrefab, AbsolutePosition{
                                                             float3{ player._x, 0.0f, player._y }
        },
                                 float3{ 1.0f, 1.0f, 1.0f }, 0.0f, _playerColor );
        if ( run.getPhase() == SurvivorsPhase::Playing )
            return;
        const int32   count  = static_cast<int32>( run.getChoices().size() );
        const float32 firstX = player._x - 0.5f * kChoiceSpacing * static_cast<float32>( count - 1 );
        for ( int32 slot = 0; slot < count; ++slot )
        {
            const bool bPicked = slot == _selectedSlot;
            (void)_choiceViews.show( manager, _choicePrefab, AbsolutePosition{
                                                                 float3{ firstX + kChoiceSpacing * static_cast<float32>( slot ), bPicked ? kPickedLift : 0.0f, player._y + kChoiceForward }
            },
                                     float3{ 1.0f, 1.0f, 1.0f }, 0.0f, bPicked ? _pickedColor : _choiceColor );
        }
    }

    void SurvivorsViewComponent::showSwarm( const SurvivorsGameModeComponent& director )
    {
        const SurvivorsRun& run = director.getRun();
        // 목록은 인스턴스 메시로 넘겨 주므로(`moveInstances`) 프레임마다 새로 잡는다. 끝 크기(`capacity`)를 미리 잡아 채우는 동안 다시 할당하지 않는다.
        const size_t                   capacity = static_cast<size_t>( MathUtil::max( 0, director.getMaxEnemyCount() ) );
        vector<InstancedMeshTransform> listEnemy;
        listEnemy.reserve( capacity );
        for ( const SurvivorsEnemy& enemy : run.getEnemies() )
        {
            const float32          size = enemy._bElite ? kEliteSize : kEnemySize;
            InstancedMeshTransform transform;
            transform._position = float3{ enemy._position._x, size * 0.5f, enemy._position._y };
            transform._scale    = float3{ size, size, size };
            listEnemy.push_back( transform );
        }
        writeInstances( "Enemies", listEnemy, director.getMaxEnemyCount() );
        vector<InstancedMeshTransform> listGem;
        listGem.reserve( capacity );
        for ( const SurvivorsGem& gem : run.getGems() )
        {
            InstancedMeshTransform transform;
            transform._position = float3{ gem._position._x, kGemSize, gem._position._y };
            transform._scale    = float3{ kGemSize, kGemSize, kGemSize };
            listGem.push_back( transform );
        }
        writeInstances( "Gems", listGem, director.getMaxEnemyCount() );
    }

    void SurvivorsViewComponent::writeInstances( const utf8* pName, vector<InstancedMeshTransform>& listInstance, int32 capacity )
    {
        InstancedMeshComponent* pMesh = getOwner().findComponentByName<InstancedMeshComponent>( hashed_string( pName ) );
        if ( pMesh == nullptr )
            return;
        // 수가 바뀌면 `moveInstances` 가 배치를 다시 짓는다 — 늘 같은 수를 내고 남는 칸은 크기 0 으로 숨긴다.
        InstancedMeshTransform hidden;
        hidden._scale = float3{ 0.0f, 0.0f, 0.0f };
        listInstance.resize( static_cast<size_t>( capacity ), hidden );
        pMesh->moveInstances( std::move( listInstance ) );
    }
} // namespace sw

#include "SurvivorsViewComponent.cpp.gen.inl"
