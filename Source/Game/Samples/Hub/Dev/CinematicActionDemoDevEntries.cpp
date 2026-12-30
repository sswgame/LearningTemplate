#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Samples/Hub/FeatureDemo/CinematicActionDemoComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCinematicField{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_playerName> kCinematicField<struct PlayerName>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_workbenchName> kCinematicField<struct WorkbenchName>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_workbenchStation> kCinematicField<struct WorkbenchStation>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_weaponRules> kCinematicField<struct WeaponRuleSet>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_rageRules> kCinematicField<struct RageRuleSet>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_finisherRule> kCinematicField<struct Finisher>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_gadgetRules> kCinematicField<struct GadgetRuleSet>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_enemyHealth> kCinematicField<struct EnemyHealth>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_upgradeTime> kCinematicField<struct UpgradeTime>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_rage> kCinematicField<struct Rage>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_playerHealth> kCinematicField<struct PlayerHealth>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_finisherCount> kCinematicField<struct FinisherCount>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_punchCount> kCinematicField<struct PunchCount>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_craftCount> kCinematicField<struct CraftCount>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_bEnraged> kCinematicField<struct Enraged>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_bListenHeld> kCinematicField<struct ListenHeld>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_bJetHeld> kCinematicField<struct JetHeld>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_bPuzzleOrdered> kCinematicField<struct PuzzleOrdered>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_pCrafter> kCinematicField<struct FieldCrafter>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_weapon> kCinematicField<struct Weapon>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_gadget> kCinematicField<struct Gadget>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_microphone> kCinematicField<struct Microphone>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_fedBreath> kCinematicField<struct FedBreath>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_listHealth> kCinematicField<struct Healths>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_listStaggered> kCinematicField<struct Staggered>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_finisherShot> kCinematicField<struct FinisherShot>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_upgrading> kCinematicField<struct Upgrading>{};
        template <>
        constexpr PrivateField<&CinematicActionDemoComponent::_upgradeRecipeID> kCinematicField<struct UpgradeRecipeID>{};
    } // namespace

    /**
     * @struct CinematicActionDemoDevEntries
     * @brief `CinematicActionDemoComponent` 의 개발 명령(`cine.*`)입니다. 시연의 조작은 이 명령뿐이고, 게임도 부르는 감시 값은 그 형식에 있다.
     */
    REFLECT()
    struct CinematicActionDemoDevEntries final : DevEntryExtension<CinematicActionDemoDevEntries, CinematicActionDemoComponent>
    {
        REFLECT_BODY();

        /** @brief 손의 무기를 @p targetName 쪽으로 던집니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.throw", Tooltip = "Throw the returning weapon toward an object" )
        bool throwAt( const hashed_string& targetName )
        {
            const GameObject* const pPlayer = findPlayer();
            const GameObject* const pTarget = findByName( targetName );
            if ( pPlayer == nullptr || pTarget == nullptr )
                return false;
            const float3 player = CinematicActionDemoComponent::readPosition( pPlayer );
            const float3 aim    = CinematicActionDemoComponent::readPosition( pTarget ) - player;
            const bool   bDone  = kCinematicField<Weapon>.edit( getTarget() ).throwFrom( player + float3{ 0.0f, CinematicActionDemoComponent::kHandHeight, 0.0f }, aim );
            if ( bDone )
                touch( "wood" );
            return bDone;
        }
        /** @brief 무기를 불러들입니다. 돌아오는 중 손에 닿기 직전이면 완벽한 받기입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.recall", Tooltip = "Recall the returning weapon" )
        bool recallWeapon()
        {
            const GameObject* const pPlayer = findPlayer();
            const float3            hand    = CinematicActionDemoComponent::readPosition( pPlayer ) + float3{ 0.0f, CinematicActionDemoComponent::kHandHeight, 0.0f };
            return pPlayer != nullptr && kCinematicField<Weapon>.edit( getTarget() ).recall( kCinematicField<WeaponRuleSet>.read( getTarget() ), hand );
        }
        /** @brief 분노 게이지가 가득이면 분노합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.rage", Tooltip = "Start the rage when the gauge is full" )
        bool startRage()
        {
            if ( kCinematicField<Rage>.edit( getTarget() ).tryActivate( kCinematicField<RageRuleSet>.read( getTarget() ) ) == false )
                return false;
            kCinematicField<Enraged>.edit( getTarget() ) = true;
            speak( BarkState::kEnragedEvent );
            touch( "metal" );
            return true;
        }
        /** @brief 비틀거리거나 빈사인 적 @p enemyName 을 처형합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.finish", Tooltip = "Finish a staggered or low-health enemy" )
        bool finish( const hashed_string& enemyName )
        {
            const vector<float32>&  listHealth = kCinematicField<Healths>.read( getTarget() );
            const size_t            index      = findLivingEnemy( enemyName );
            const GameObject* const pPlayer    = findPlayer();
            if ( index >= listHealth.size() || pPlayer == nullptr )
                return false;
            const FinisherRule& rule        = kCinematicField<Finisher>.read( getTarget() );
            const float32       enemyHealth = kCinematicField<EnemyHealth>.read( getTarget() );
            const float32       distance    = float3::getDistance( CinematicActionDemoComponent::readPosition( pPlayer ), CinematicActionDemoComponent::readPosition( findByName( enemyName ) ) );
            if ( rule.canFinish( listHealth[index] / enemyHealth, kCinematicField<Staggered>.read( getTarget() )[index] == SW_TRUE, distance ) == false )
                return false;
            damageEnemy( index, enemyHealth );
            ++kCinematicField<FinisherCount>.edit( getTarget() );
            if ( kCinematicField<Rage>.read( getTarget() ).isActive() )
                kCinematicField<PlayerHealth>.edit( getTarget() ) += rule._enragedHeal;
            speak( BarkState::kFinisherEvent );
            touch( "flesh" );
            ReflectedMethod<void( bool )>::call( getTarget(), "showFinisherCamera", true );
            kCinematicField<FinisherShot>.edit( getTarget() ).start( kFinisherShotTime );
            return true;
        }
        /** @brief 듣기 모드 버튼입니다. 0 이 아니면 누른 것입니다. */
        FUNCTION( DevCommand = "cine.listen", Tooltip = "Hold (1) or release (0) listen mode" )
        void listen( float32 held ) { kCinematicField<ListenHeld>.edit( getTarget() ) = held != 0.0f; }
        /** @brief 동행이 적 @p enemyName 을 비틀거리게 합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.assist", Tooltip = "Companion staggers an enemy" )
        bool assist( const hashed_string& enemyName )
        {
            const size_t index = findLivingEnemy( enemyName );
            if ( index >= kCinematicField<Healths>.read( getTarget() ).size() )
                return false;
            kCinematicField<Staggered>.edit( getTarget() )[index] = SW_TRUE;
            speak( BarkState::kAssistEvent );
            return true;
        }
        /** @brief 동행이 레버로 가서 퍼즐을 풉니다. */
        FUNCTION( DevCommand = "cine.puzzle", Tooltip = "Send the companion to the puzzle lever" )
        void solvePuzzle() { kCinematicField<PuzzleOrdered>.edit( getTarget() ) = true; }
        /** @brief 장치를 갈아 끼웁니다(`jet` · `arm`). */
        [[nodiscard]] FUNCTION( DevCommand = "cine.equip", Tooltip = "Swap the gadget: jet or arm" )
        bool equip( const hashed_string& gadgetName )
        {
            GadgetSlot&        gadget = kCinematicField<Gadget>.edit( getTarget() );
            const GadgetRules& rules  = kCinematicField<GadgetRuleSet>.read( getTarget() );
            if ( gadgetName == hashed_string{ "jet" } )
                gadget.equip( GadgetType::Jet, rules );
            else if ( gadgetName == hashed_string{ "arm" } )
                gadget.equip( GadgetType::ExtendArm, rules );
            else
                return false;
            touch( "metal" );
            return true;
        }
        /** @brief 분사 버튼입니다. 0 이 아니면 누른 것입니다. */
        FUNCTION( DevCommand = "cine.jet", Tooltip = "Hold (1) or release (0) the jet" )
        void holdJet( float32 held ) { kCinematicField<JetHeld>.edit( getTarget() ) = held != 0.0f; }
        /** @brief 늘어나는 팔로 적을 칩니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.punch", Tooltip = "Punch an enemy with the extending arm" )
        bool punch( const hashed_string& enemyName )
        {
            const size_t            index   = findLivingEnemy( enemyName );
            const GameObject* const pPlayer = findPlayer();
            if ( index >= kCinematicField<Healths>.read( getTarget() ).size() || pPlayer == nullptr )
                return false;
            const GadgetRules& rules    = kCinematicField<GadgetRuleSet>.read( getTarget() );
            const float32      distance = float3::getDistance( CinematicActionDemoComponent::readPosition( pPlayer ), CinematicActionDemoComponent::readPosition( findByName( enemyName ) ) );
            if ( kCinematicField<Gadget>.edit( getTarget() ).punch( rules, distance ) == false )
                return false;
            damageEnemy( index, rules._armDamage );
            kCinematicField<Rage>.edit( getTarget() ).addHits( kCinematicField<RageRuleSet>.read( getTarget() ), 1 );
            ++kCinematicField<PunchCount>.edit( getTarget() );
            touch( "flesh" );
            return true;
        }
        /** @brief 그 자리에서 만듭니다(현장 제작). */
        [[nodiscard]] FUNCTION( DevCommand = "cine.craft", Tooltip = "Craft a field recipe from the player's bag" )
        bool craftField( const hashed_string& recipeID )
        {
            InventoryComponent* const  pBag     = findPlayerBag();
            const unique_ptr<Crafter>& pCrafter = kCinematicField<FieldCrafter>.read( getTarget() );
            const bool                 bReady   = pBag != nullptr && pCrafter != nullptr;
            if ( bReady == false || pCrafter->craft( recipeID, pBag->requireInventory(), hashed_string{}, 1 ) != CraftResult::Ok )
                return false;
            ++kCinematicField<CraftCount>.edit( getTarget() );
            touch( "wood" );
            return true;
        }
        /** @brief 작업대 곁에서 무기 개조를 시작합니다. 손질하는 시간이 지나면 끝납니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.mod", Tooltip = "Start a weapon modification at the workbench" )
        bool modifyWeapon( const hashed_string& recipeID )
        {
            InventoryComponent* const  pBag      = findPlayerBag();
            const GameObject* const    pBench    = findByName( kCinematicField<WorkbenchName>.read( getTarget() ) );
            const unique_ptr<Crafter>& pCrafter  = kCinematicField<FieldCrafter>.read( getTarget() );
            Countdown&                 upgrading = kCinematicField<Upgrading>.edit( getTarget() );
            const bool                 bReady    = pBag != nullptr && pBench != nullptr && pCrafter != nullptr;
            const bool                 bBusy     = upgrading.isActive() || kCinematicField<Weapon>.read( getTarget() ).getPhase() != ReturningWeaponPhase::Held;
            if ( bReady == false || bBusy )
                return false;
            const float32 distance = float3::getDistance( CinematicActionDemoComponent::readPosition( findPlayer() ), CinematicActionDemoComponent::readPosition( pBench ) );
            const bool    bAtBench = distance <= kBenchDistance;
            if ( bAtBench == false || pCrafter->evaluate( recipeID, pBag->requireInventory(), kCinematicField<WorkbenchStation>.read( getTarget() ), 1 ) != CraftResult::Ok )
                return false;
            kCinematicField<UpgradeRecipeID>.edit( getTarget() ) = recipeID;
            upgrading.start( kCinematicField<UpgradeTime>.read( getTarget() ) );
            return true;
        }
        /** @brief 마이크를 켜고(1) 끕니다(0). 허용되지 않거나 장치가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.mic", Tooltip = "Open (1) or close (0) the microphone for breath input" )
        bool useMicrophone( float32 on )
        {
            MicrophoneDevice& microphone = kCinematicField<Microphone>.edit( getTarget() );
            if ( on != 0.0f )
                return getTarget().canUseMicrophone() && microphone.open();
            microphone.close();
            return true;
        }
        /** @brief 마이크 대신 쓸 입김 세기입니다. 0 이면 마이크를 읽습니다(장치 없는 시나리오가 씁니다). */
        FUNCTION( DevCommand = "cine.breath", Tooltip = "Feed a breath level instead of the microphone; 0 reads the microphone" )
        void feedBreath( float32 level ) { kCinematicField<FedBreath>.edit( getTarget() ) = level; }

    private:
        static constexpr float32  kBenchDistance    = 2.5f; ///< 작업대 곁으로 치는 거리(m)
        static constexpr Duration kFinisherShotTime = Duration::fromMilliseconds( 1200 );

        GameObject*         findByName( const hashed_string& name ) const { return ReflectedMethod<GameObject*( const hashed_string& )>::call( getTarget(), "findByName", name ); }
        GameObject*         findPlayer() const { return findByName( kCinematicField<PlayerName>.read( getTarget() ) ); }
        InventoryComponent* findPlayerBag() const { return ReflectedMethod<InventoryComponent*()>::call( getTarget(), "findPlayerBag" ); }
        size_t              findLivingEnemy( const hashed_string& enemyName ) const { return ReflectedMethod<size_t( const hashed_string& )>::call( getTarget(), "findLivingEnemy", enemyName ); }
        void                damageEnemy( size_t index, float32 damage ) { ReflectedMethod<void( size_t, float32 )>::call( getTarget(), "damageEnemy", index, damage ); }
        void                speak( const utf8* pEventName ) { ReflectedMethod<void( const utf8* )>::call( getTarget(), "speak", pEventName ); }
        void                touch( const utf8* pSurface ) { ReflectedMethod<void( const utf8* )>::call( getTarget(), "touch", pSurface ); }
    };
} // namespace sw

#include "CinematicActionDemoDevEntries.cpp.gen.inl"
