/**
 * @file FeatureDemoDevCommands.cpp
 * @brief 기능 시연 컴포넌트(차례 · 경비 · 제작 · 스마트 오브젝트)의 개발 명령입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"

#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/HidingSpotComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthObserverComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/BarricadeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/InfectedComponent.h"
#include "Game/Samples/Hub/FeatureDemo/CraftingDemoComponent.h"
#include "Game/Samples/Hub/FeatureDemo/GuardDemoComponent.h"
#include "Game/Samples/Hub/FeatureDemo/HeroShooterDemoComponent.h"
#include "Game/Samples/Hub/FeatureDemo/SmartObjectDemoComponent.h"
#include "Game/Samples/Hub/FeatureDemo/StealthDemoComponent.h"
#include "Game/Samples/Hub/FeatureDemo/TurnOrderDemoComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 시연 명령이 함께 쓰는 대상 찾기입니다. */
        struct FeatureDemoCommandInternal
        {
            /** @brief 활성 씬에서 이름 @p objectName 의 열린 시연(@p TDemo)입니다. 없으면 까닭을 담은 실패입니다. */
            template <typename TDemo>
            [[nodiscard]] static expected<TDemo*, DevCommandFailure> findStarted( const string& objectName )
            {
                const expected<TDemo*> demo = AutomationTarget::findStartedComponentInActiveScene<TDemo>( objectName );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                return *demo;
            }
        };

        /** @brief `hero.shooter <demo object> <verb> …` 하나가 시연의 모든 조작을 받습니다. */
        struct HeroShooterDemoDevCommandsInternal
        {
            /** @brief `<verb>` 뒤의 인자를 정수로 읽습니다. 없거나 정수가 아니면 false 입니다. */
            [[nodiscard]] static bool readInt( const vector<string>& listArgument, size_t index, int32& outValue )
            {
                return index < listArgument.size() && StringUtil::parseInt( listArgument[index], outValue );
            }

            static DevCommandResult run( const vector<string>& listArgument )
            {
                const expected<HeroShooterDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<HeroShooterDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                HeroShooterDemoComponent& target = **demo;
                const string&             verb   = listArgument[1];
                int32                     first  = 0;
                int32                     third  = 0;
                int32                     fourth = 0;
                const bool                bFirst = readInt( listArgument, 2, first );
                const bool                bThird = readInt( listArgument, 3, third );
                const bool                bPair  = bFirst && bThird;
                const bool                bFour  = readInt( listArgument, 4, fourth );
                const bool                bNamed = bFirst && listArgument.size() > 3;
                const bool                bThree = bPair && bFour;

                if ( verb == "pick" )
                {
                    if ( bNamed == false || bFour == false )
                        return DevCommandFailure::invalidArguments();
                    const HeroPickResult result = target.pickHero( first, hashed_string( listArgument[3].c_str() ), fourth != 0 );
                    return DevCommandReply::okFormat( "pick result %#, %#", static_cast<int32>( result ), target.getHeroText() );
                }
                if ( verb == "hit" && bPair )
                    target.hitEnemy( first, third );
                else if ( verb == "ultimate" && bFirst )
                    return DevCommandReply::okFormat( "used %#, %#", target.useUltimate( first ) ? 1 : 0, target.getHeroText() );
                else if ( verb == "event" )
                    target.startEvent();
                else if ( verb == "contribute" && bPair )
                    target.contribute( first, third );
                else if ( verb == "bonus" && bFirst )
                    target.advanceBonus( first );
                else if ( verb == "pause" )
                    target.togglePause();
                else if ( verb == "order" && bNamed )
                    target.issueOrder( first, hashed_string( listArgument[3].c_str() ), bFour ? fourth : PauseOrder::kNoTarget );
                else if ( verb == "stranger" && bFirst )
                    target.moveStranger( static_cast<float32>( first ) );
                else if ( verb == "ping" && bFirst )
                    target.ping( first );
                else if ( verb == "dash" && bFirst )
                    return DevCommandReply::okFormat( "dash %#", target.dash( static_cast<float32>( first ) ) ? 1 : 0 );
                else if ( verb == "claim" )
                    return DevCommandReply::okFormat( "claim %#, %#", target.claimSeasonReward() ? 1 : 0, target.getSeasonText() );
                else if ( verb == "strike" && bThree )
                    target.strikeBoss( first, static_cast<float32>( third ), static_cast<float32>( fourth ) );
                else if ( verb == "execute" && bFirst )
                    return DevCommandReply::okFormat( "execute %#, %#", target.executeBoss( first ) ? 1 : 0, target.getBossText() );
                else if ( verb == "down" && bFirst )
                    target.downHero( first );
                else if ( verb == "revive" && bPair )
                    return DevCommandReply::okFormat( "revive %#, %#", target.reviveHero( first, third ) ? 1 : 0, target.getLifeText() );
                else
                    return DevCommandFailure::invalidArguments();
                return DevCommandReply::okFormat( "%# / %#", target.getHeroText(), target.getEventText() );
            }
        };

        struct TurnOrderDemoDevCommandsInternal
        {
            /** @brief 명령 인자 `<demo object> <combatant> …` 의 앞 둘을 읽습니다. 시연이 없거나 없는 행위자면 까닭을 담은 실패입니다. */
            [[nodiscard]] static expected<TurnOrderDemoComponent*, DevCommandFailure> findTurnCombatant( const vector<string>& listArgument, int32& outCombatantID )
            {
                if ( StringUtil::parseInt( listArgument[1], outCombatantID ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<TurnOrderDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false || ( *demo )->hasCombatant( outCombatantID ) )
                    return demo;
                return DevCommandFailure::makeFormat( "no actor %# in the turn order", outCombatantID );
            }

            [[nodiscard]] static DevCommandReply describeTurn( const TurnOrderDemoComponent& demo )
            {
                return DevCommandReply::okFormat( "turn %#, next %#", demo.getCurrentCombatant(), demo.getOrderText() );
            }

            static DevCommandResult runNext( const vector<string>& listArgument )
            {
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<TurnOrderDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                ( *demo )->advanceTurn();
                return describeTurn( **demo );
            }

            static DevCommandResult runDelay( const vector<string>& listArgument )
            {
                float32 amount      = 0.0f;
                int32   combatantID = 0;
                if ( StringUtil::parseFloat( listArgument[2], amount ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo = findTurnCombatant( listArgument, combatantID );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                ( *demo )->delayCombatant( combatantID, amount );
                return describeTurn( **demo );
            }

            static DevCommandResult runPriority( const vector<string>& listArgument )
            {
                int32 priority    = 0;
                int32 combatantID = 0;
                if ( StringUtil::parseInt( listArgument[2], priority ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo = findTurnCombatant( listArgument, combatantID );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                ( *demo )->setPriority( combatantID, priority );
                return describeTurn( **demo );
            }

            static DevCommandResult runRemove( const vector<string>& listArgument )
            {
                int32                                                      combatantID = 0;
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo        = findTurnCombatant( listArgument, combatantID );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                ( *demo )->removeCombatant( combatantID );
                return describeTurn( **demo );
            }
        };

        struct GuardDemoDevCommandsInternal
        {
            static DevCommandResult runLock( const vector<string>& listArgument )
            {
                const expected<GuardDemoComponent*, DevCommandFailure> guard = FeatureDemoCommandInternal::findStarted<GuardDemoComponent>( listArgument[0] );
                if ( guard.has_value() == false )
                    return DevCommandFailure::make( guard.error() );
                (void)( *guard )->lockOnBestTarget(); // 잡을 것이 없으면 풀린 채다 — 답과 상태 칸이 알린다
                return DevCommandReply::okFormat( "locked %#", ( *guard )->getLockedTarget() );
            }

            static DevCommandResult runCycle( const vector<string>& listArgument )
            {
                const bool bRight = StringUtil::equals( listArgument[1], "right", TextCase::IgnoreCase );
                const bool bLeft  = StringUtil::equals( listArgument[1], "left", TextCase::IgnoreCase );
                if ( bRight == false && bLeft == false )
                    return DevCommandFailure::invalidArguments();
                const expected<GuardDemoComponent*, DevCommandFailure> guard = FeatureDemoCommandInternal::findStarted<GuardDemoComponent>( listArgument[0] );
                if ( guard.has_value() == false )
                    return DevCommandFailure::make( guard.error() );
                ( *guard )->cycleLockOnTarget( bRight ? 1 : -1 );
                return DevCommandReply::okFormat( "locked %#", ( *guard )->getLockedTarget() );
            }

            static DevCommandResult runRelease( const vector<string>& listArgument )
            {
                const expected<GuardDemoComponent*, DevCommandFailure> guard = FeatureDemoCommandInternal::findStarted<GuardDemoComponent>( listArgument[0] );
                if ( guard.has_value() == false )
                    return DevCommandFailure::make( guard.error() );
                ( *guard )->clearLockOn();
                return DevCommandReply::ok( "released" );
            }

            /** @brief `noise.report <object> <radius>` — 자극 원천이 낸 소리 반경(m)을 겁니다. 0 이면 거둡니다. */
            static DevCommandResult runNoise( const vector<string>& listArgument )
            {
                float32 radius = 0.0f;
                if ( StringUtil::parseFloat( listArgument[1], radius ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<AIStimulusSourceComponent*> source = AutomationTarget::findComponentInActiveScene<AIStimulusSourceComponent>( listArgument[0] );
                if ( source.has_value() == false )
                    return DevCommandFailure::make( source.error() );
                ( *source )->reportNoise( radius );
                return DevCommandReply::okFormat( "%# makes noise of radius %#", listArgument[0], radius );
            }

            /** @brief `smoke.hole <object> <radius>` — 연막 구름 가운데에 폭발 구멍을 냅니다. */
            static DevCommandResult runSmokeHole( const vector<string>& listArgument )
            {
                float32 radius = 0.0f;
                if ( StringUtil::parseFloat( listArgument[1], radius ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SmokeCloudComponent*> smoke = AutomationTarget::findComponentInActiveScene<SmokeCloudComponent>( listArgument[0] );
                if ( smoke.has_value() == false )
                    return DevCommandFailure::make( smoke.error() );
                GameObjectManager* pManager = ( *smoke )->getOwner().getMutableManager();
                SmokeHoleQueueSubsystem::addHole( *pManager, SmokeHole::makeBlast( ( *smoke )->getWorldPosition(), radius ) );
                return DevCommandReply::okFormat( "opened a hole of radius %# in %#", radius, listArgument[0] );
            }
        };

        struct CraftingDemoDevCommandsInternal
        {
            static DevCommandResult runEnqueue( const vector<string>& listArgument )
            {
                int32      count     = 1;
                const bool bBadCount = listArgument.size() == 3 && StringUtil::parseInt( listArgument[2], count ) == false;
                if ( bBadCount )
                    return DevCommandFailure::invalidArguments();
                const expected<CraftingDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<CraftingDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                if ( ( *demo )->enqueue( hashed_string( listArgument[1] ), count ).has_value() == false )
                    return DevCommandFailure::make( "the crafting demo has no character with a bag" );
                return DevCommandReply::okFormat( "craft %# x%#: %#", listArgument[1], count, ( *demo )->getLastResult().c_str() ); // 거절도 명령의 답이다
            }

            static DevCommandResult runCancel( const vector<string>& listArgument )
            {
                int32 index = 0;
                if ( StringUtil::parseInt( listArgument[1], index ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CraftingDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<CraftingDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                if ( ( *demo )->cancel( index ) == false )
                    return DevCommandFailure::make( "not cancelled (no such job or no room for its inputs)" );
                return DevCommandReply::ok( "cancelled" );
            }

            static DevCommandResult runLearn( const vector<string>& listArgument )
            {
                const expected<CraftingDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<CraftingDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                ( *demo )->learn( hashed_string( listArgument[1] ) );
                return DevCommandReply::okFormat( "learned %#", listArgument[1] );
            }

            static DevCommandResult runLevel( const vector<string>& listArgument )
            {
                int32 level = 0;
                if ( StringUtil::parseInt( listArgument[1], level ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CraftingDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<CraftingDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                ( *demo )->setLevel( level );
                return DevCommandReply::okFormat( "crafting level %#", level );
            }
        };

        struct SmartObjectDemoDevCommandsInternal
        {
            static constexpr float32 kMaxHour = 24.0f; ///< 첫날의 끝

            /** @brief `schedule.advance <demo object> <hour>` — 첫날 그 시각(소수 시간)까지 일정을 흘립니다. */
            static DevCommandResult runAdvance( const vector<string>& listArgument )
            {
                float32 hour = 0.0f;
                if ( DevCommandRegistrySubsystem::readFloatArgument( listArgument[1], 0.0f, kMaxHour, hour ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SmartObjectDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<SmartObjectDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                ( *demo )->advanceToMinute( static_cast<int32>( hour * static_cast<float32>( constant::time::kMinutesPerHour ) ) );
                return DevCommandReply::okFormat( "schedule at hour %#", hour );
            }
        };

        struct SurvivalDemoDevCommandsInternal
        {
            /** @brief `survival.act <object> <action>` — 그 오브젝트의 욕구 행동(붕대 · 항생제)을 합니다. */
            static DevCommandResult runAct( const vector<string>& listArgument )
            {
                const expected<NeedsComponent*> needs = AutomationTarget::findComponentInActiveScene<NeedsComponent>( listArgument[0] );
                if ( needs.has_value() == false )
                    return DevCommandFailure::make( needs.error() );
                if ( ( *needs )->applyAction( hashed_string{ listArgument[1] } ) == false )
                    return DevCommandFailure::make( "unknown action" );
                return DevCommandReply::okFormat( "%# did %#", listArgument[0], listArgument[1] );
            }

            /** @brief 인자의 바리케이드에 양을 @p apply 로 적용합니다. */
            static DevCommandResult applyToBarricade( const vector<string>& listArgument, void ( BarricadeComponent::*apply )( float32 ), const utf8* pDone )
            {
                int32 amount = 0;
                if ( StringUtil::parseInt( listArgument[1], amount ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<BarricadeComponent*> barricade = AutomationTarget::findComponentInActiveScene<BarricadeComponent>( listArgument[0] );
                if ( barricade.has_value() == false )
                    return DevCommandFailure::make( barricade.error() );
                ( ( *barricade )->*apply )( static_cast<float32>( amount ) );
                return DevCommandReply::okFormat( "%# %#", listArgument[0], pDone );
            }

            /** @brief `survival.repair <object> <amount>` — 바리케이드를 고칩니다. */
            static DevCommandResult runRepair( const vector<string>& listArgument ) { return applyToBarricade( listArgument, &BarricadeComponent::repair, "repaired" ); }

            /** @brief `survival.damage <object> <amount>` — 바리케이드를 상하게 합니다(시나리오의 수리 준비). */
            static DevCommandResult runDamage( const vector<string>& listArgument ) { return applyToBarricade( listArgument, &BarricadeComponent::damage, "damaged" ); }

            /** @brief `survival.hit <object> <damage> <legDamage>` — 위협을 때립니다(무기 판정이 없는 시연용). */
            static DevCommandResult runHit( const vector<string>& listArgument )
            {
                int32 amount    = 0;
                int32 legAmount = 0;
                if ( StringUtil::parseInt( listArgument[1], amount ) == false || StringUtil::parseInt( listArgument[2], legAmount ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<InfectedComponent*> threat = AutomationTarget::findComponentInActiveScene<InfectedComponent>( listArgument[0] );
                if ( threat.has_value() == false )
                    return DevCommandFailure::make( threat.error() );
                GameObjectManager* pManager = ( *threat )->findMutableManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::make( "no scene" );
                ( *threat )->damage( *pManager, static_cast<float32>( amount ), static_cast<float32>( legAmount ) );
                return DevCommandReply::okFormat( "%# hit", listArgument[0] );
            }
        };

        struct StealthDemoDevCommandsInternal
        {
            /** @brief `stealth.crime <demo object> <crime>` 등 시연 하나를 고르는 명령이 함께 쓰는 답입니다. */
            [[nodiscard]] static DevCommandResult reply( bool bDone, const char* pRefusal )
            {
                if ( bDone == false )
                    return DevCommandFailure::make( pRefusal );
                return DevCommandReply::ok( "done" );
            }

            static DevCommandResult runCrime( const vector<string>& listArgument )
            {
                const expected<StealthDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<StealthDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                const hashed_string regionID = listArgument.size() > 2 ? hashed_string{ listArgument[2] } : hashed_string{};
                return reply( ( *demo )->commitCrime( hashed_string{ listArgument[1] }, regionID ), "unknown crime or not punishable there" );
            }

            static DevCommandResult runSurrender( const vector<string>& listArgument )
            {
                const expected<StealthDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<StealthDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                return reply( ( *demo )->surrender(), "no bounty to answer for" );
            }

            static DevCommandResult runEscort( const vector<string>& listArgument )
            {
                const expected<StealthDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<StealthDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                return reply( ( *demo )->escort( hashed_string{ listArgument[1] } ), "not arrested, or no such cell" );
            }

            static DevCommandResult runConfine( const vector<string>& listArgument )
            {
                const expected<StealthDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<StealthDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                return reply( ( *demo )->confine( hashed_string{ listArgument[1] }, hashed_string{ listArgument[2] } ), "already held, or the cell is full" );
            }

            static DevCommandResult runEscape( const vector<string>& listArgument )
            {
                const expected<StealthDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<StealthDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                return reply( ( *demo )->escape( hashed_string{ listArgument[1] } ), "not in custody" );
            }

            static DevCommandResult runServe( const vector<string>& listArgument )
            {
                int32 days = 0;
                if ( StringUtil::parseInt( listArgument[1], days ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<StealthDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<StealthDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                ( *demo )->serveDays( days, hashed_string{ listArgument[2] } );
                return DevCommandReply::ok( "served" );
            }

            static DevCommandResult runBail( const vector<string>& listArgument )
            {
                const expected<StealthDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<StealthDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return DevCommandFailure::make( demo.error() );
                return reply( ( *demo )->payBail( hashed_string{ listArgument[1] } ), "no bail or not enough money" );
            }

            /** @brief `stealth.use <object> <user>` — 상호작용을 끝냅니다(카메라 해킹). */
            static DevCommandResult runUse( const vector<string>& listArgument )
            {
                const expected<InteractableComponent*> used = AutomationTarget::findComponentInActiveScene<InteractableComponent>( listArgument[0] );
                if ( used.has_value() == false )
                    return DevCommandFailure::make( used.error() );
                const expected<GameObject*> user = AutomationTarget::findInActiveScene( listArgument[1] );
                if ( user.has_value() == false )
                    return DevCommandFailure::make( user.error() );
                ( *used )->completeInteraction( **user );
                return DevCommandReply::okFormat( "%# used %#", listArgument[1], listArgument[0] );
            }

            /** @brief `stealth.give <object> <item>` — 그 오브젝트의 가방에 하나 넣습니다(압수 검사용). */
            static DevCommandResult runGive( const vector<string>& listArgument )
            {
                const expected<InventoryComponent*> bag = AutomationTarget::findComponentInActiveScene<InventoryComponent>( listArgument[0] );
                if ( bag.has_value() == false )
                    return DevCommandFailure::make( bag.error() );
                const bool bGiven = ( *bag )->isOpen() && ( *bag )->requireInventory().addItem( hashed_string{ listArgument[1] }, 1 ) == 1;
                return reply( bGiven, "the bag is closed or does not take the item" );
            }

            /** @brief `stealth.hide <spot> <object>` — 몸 · 사람을 은신처에 넣습니다. */
            static DevCommandResult runHide( const vector<string>& listArgument )
            {
                const expected<HidingSpotComponent*> spot = AutomationTarget::findComponentInActiveScene<HidingSpotComponent>( listArgument[0] );
                if ( spot.has_value() == false )
                    return DevCommandFailure::make( spot.error() );
                const expected<GameObject*> who = AutomationTarget::findInActiveScene( listArgument[1] );
                if ( who.has_value() == false )
                    return DevCommandFailure::make( who.error() );
                return reply( ( *spot )->enter( **who ), "no free hiding slot" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( StealthCrime, "stealth.crime", "stealth.crime <demo object> <crime> [region]", "Commit a crime at the player in a stealth demo (region defaults to the demo's)", &StealthDemoDevCommandsInternal::runCrime );
    SW_DEV_COMMAND( StealthSurrender, "stealth.surrender", "stealth.surrender <demo object>", "Surrender (arrest)", &StealthDemoDevCommandsInternal::runSurrender );
    SW_DEV_COMMAND( StealthEscort, "stealth.escort", "stealth.escort <demo object> <cell object>", "Walk the arrested player to the cell, jail there and confiscate the bag", &StealthDemoDevCommandsInternal::runEscort );
    SW_DEV_COMMAND( StealthConfine, "stealth.confine", "stealth.confine <demo object> <captive object> <cell object>", "Capture a character or a monster into a cell", &StealthDemoDevCommandsInternal::runConfine );
    SW_DEV_COMMAND( StealthEscape, "stealth.escape", "stealth.escape <demo object> <cell object>", "Break out of the cell", &StealthDemoDevCommandsInternal::runEscape );
    SW_DEV_COMMAND( StealthServe, "stealth.serve", "stealth.serve <demo object> <days> <cell object>", "Serve days of the sentence", &StealthDemoDevCommandsInternal::runServe );
    SW_DEV_COMMAND( StealthBail, "stealth.bail", "stealth.bail <demo object> <cell object>", "Pay bail and leave the cell", &StealthDemoDevCommandsInternal::runBail );
    SW_DEV_COMMAND( StealthUse, "stealth.use", "stealth.use <object> <user>", "Finish the interaction of an object (hacking a camera)", &StealthDemoDevCommandsInternal::runUse );
    SW_DEV_COMMAND( StealthGive, "stealth.give", "stealth.give <object> <item>", "Put one item into the bag of an object", &StealthDemoDevCommandsInternal::runGive );
    SW_DEV_COMMAND( StealthHide, "stealth.hide", "stealth.hide <spot object> <object>", "Put an object into a hiding spot", &StealthDemoDevCommandsInternal::runHide );
    SW_DEV_COMMAND( SurvivalAct, "survival.act", "survival.act <object> <action>", "Apply a needs action (bandage, antibiotic) to an object", &SurvivalDemoDevCommandsInternal::runAct );
    SW_DEV_COMMAND( SurvivalRepair, "survival.repair", "survival.repair <object> <amount>", "Repair a barricade", &SurvivalDemoDevCommandsInternal::runRepair );
    SW_DEV_COMMAND( SurvivalDamage, "survival.damage", "survival.damage <object> <amount>", "Damage a barricade", &SurvivalDemoDevCommandsInternal::runDamage );
    SW_DEV_COMMAND( SurvivalHit, "survival.hit", "survival.hit <object> <damage> <legDamage>", "Damage a threat and its legs", &SurvivalDemoDevCommandsInternal::runHit );
    SW_DEV_COMMAND( HeroShooter, "hero.shooter", "hero.shooter <demo object> <verb> [args...]", "Drive the hero shooter demo (pick, hit, ultimate, event, contribute, bonus, pause, order, stranger, ping, dash, claim, strike, execute, down, revive)", &HeroShooterDemoDevCommandsInternal::run );
    SW_DEV_COMMAND( TurnNext, "turn.next", "turn.next <demo object>", "Give the turn to the next actor of a turn order demo", &TurnOrderDemoDevCommandsInternal::runNext );
    SW_DEV_COMMAND( TurnDelay, "turn.delay", "turn.delay <demo object> <actor> <turns>", "Delay an actor of a timeline turn order demo", &TurnOrderDemoDevCommandsInternal::runDelay );
    SW_DEV_COMMAND( TurnPriority, "turn.priority", "turn.priority <demo object> <actor> <priority>", "Set an actor's priority and restart the round of a turn order demo", &TurnOrderDemoDevCommandsInternal::runPriority );
    SW_DEV_COMMAND( TurnRemove, "turn.remove", "turn.remove <demo object> <actor>", "Take an actor out of a turn order demo", &TurnOrderDemoDevCommandsInternal::runRemove );
    SW_DEV_COMMAND( GuardLock, "guard.lock", "guard.lock <guard object>", "Lock on to the best target the guard sees", &GuardDemoDevCommandsInternal::runLock );
    SW_DEV_COMMAND( GuardCycle, "guard.cycle", "guard.cycle <guard object> <left|right>", "Move the guard's lock to the next target on that side", &GuardDemoDevCommandsInternal::runCycle );
    SW_DEV_COMMAND( GuardRelease, "guard.release", "guard.release <guard object>", "Release the guard's lock", &GuardDemoDevCommandsInternal::runRelease );
    SW_DEV_COMMAND( NoiseReport, "noise.report", "noise.report <object> <radius>", "Set the noise radius of a stimulus source (0 clears it)", &GuardDemoDevCommandsInternal::runNoise );
    SW_DEV_COMMAND( SmokeHoleBlast, "smoke.hole", "smoke.hole <smoke object> <radius>", "Blow a blast hole into the middle of a smoke cloud", &GuardDemoDevCommandsInternal::runSmokeHole );
    SW_DEV_COMMAND( CraftEnqueue, "craft.enqueue", "craft.enqueue <demo object> <recipe> [count]", "Queue a recipe at a crafting demo", &CraftingDemoDevCommandsInternal::runEnqueue );
    SW_DEV_COMMAND( CraftCancel, "craft.cancel", "craft.cancel <demo object> <job index>", "Cancel a queued job of a crafting demo and return its inputs", &CraftingDemoDevCommandsInternal::runCancel );
    SW_DEV_COMMAND( CraftLearn, "craft.learn", "craft.learn <demo object> <recipe>", "Learn a recipe at a crafting demo", &CraftingDemoDevCommandsInternal::runLearn );
    SW_DEV_COMMAND( CraftLevel, "craft.level", "craft.level <demo object> <level>", "Set the crafting level of a crafting demo", &CraftingDemoDevCommandsInternal::runLevel );
    SW_DEV_COMMAND( ScheduleAdvance, "schedule.advance", "schedule.advance <demo object> <hour>", "Advance the schedule of a smart object demo to an hour of day 0",
                    &SmartObjectDemoDevCommandsInternal::runAdvance );
} // namespace sw
