/**
 * @file CharacterDebugDevCommands.cpp
 * @brief 무적 치트 `cheat.god` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Dev/Game/Gameplay/Character/CharacterDebugSubsystem.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct CharacterDebugDevCommandsInternal
        {
            /**
             * @brief 플레이어의 몸(플레이어 조종자가 쥐었거나, 접속이 의도를 내거나, 플레이어가 자동 빙의하는 폰)을 모읍니다.
             * @details 서버의 접속 자리는 원격 조종자가 쥐어 종류가 `Other` 라 입력 연결을 보고, 자동 플레이 중에는 AI 조종자가 쥐고 있어 빙의 설정을 본다.
             */
            static void collectPlayerBodies( GameObjectManager& manager, vector<GameObject*>& outListBody )
            {
                for ( PawnComponent* const pPawn : manager.getComponentRegistry().getAll<PawnComponent>() )
                {
                    const bool bControlled = ControlSystem::findControllerType( manager, *pPawn ) == PawnControllerType::Player || pPawn->getInputPeer() != 0;
                    if ( bControlled || PawnComponent::findPlayerIndex( pPawn->getAutoPossess() ).has_value() )
                        outListBody.push_back( &pPawn->getOwner() );
                }
            }

            /** @brief `cheat.god [on|off]` — 플레이어의 몸의 무적입니다. 인자가 없으면 첫 몸의 지금 값을 뒤집어 모두 같게 둡니다. */
            static DevCommandResult runPlayerGod( optional<bool> wanted )
            {
                GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                vector<GameObject*> listBody;
                collectPlayerBodies( *pManager, listBody );
                if ( listBody.empty() )
                    return DevCommandFailure::make( "cheat.god: no player body in the active scene" );
                const bool bImmune      = wanted.has_value() ? *wanted : CharacterDebugSubsystem::isBodyImmune( *listBody.front() ) == false;
                int32      appliedCount = 0;
                for ( GameObject* const pBody : listBody )
                {
                    appliedCount += CharacterDebugSubsystem::setBodyImmune( *pBody, bImmune ) ? 1 : 0;
                }
                if ( appliedCount == 0 )
                    return DevCommandFailure::make( "cheat.god: no player body has an ability system or health" );
                return DevCommandReply::okFormat( "cheat.god %# for %# player body(ies)", bImmune ? "on" : "off", appliedCount );
            }

            /** @brief `cheat.god <character> [on|off]` — 그 캐릭터의 개체(이미 선 것과 앞으로 서는 것)의 무적입니다. */
            static DevCommandResult runCharacterGod( const hashed_string& characterID, optional<bool> wanted )
            {
                ICharacterDebugSubsystem* const pRules = GameInstanceSubsystem::findSubsystem<ICharacterDebugSubsystem>();
                if ( pRules == nullptr )
                    return DevCommandFailure::make( "cheat.god: no running game instance" );
                const bool bImmune = wanted.has_value() ? *wanted : pRules->isInvulnerable( characterID ) == false;
                pRules->setInvulnerable( characterID, bImmune );
                return DevCommandReply::okFormat( "cheat.god %# for character %#", bImmune ? "on" : "off", characterID.c_str() );
            }

            /** @brief `cheat.god [character] [on|off]` — 첫 낱말이 참 · 거짓 글이 아니면 캐릭터 id 입니다. */
            static DevCommandResult runGod( const vector<string>& listArgument )
            {
                bool         bValue   = false;
                const bool   bHasID   = listArgument.empty() == false && StringUtil::tryParseBool( listArgument[0], bValue ) == false;
                const size_t valueAt  = bHasID ? 1 : 0;
                const bool   bHasWant = listArgument.size() > valueAt;
                if ( listArgument.size() > valueAt + 1 || DevCommandRegistrySubsystem::readOptionalBoolArgument( listArgument, valueAt, bValue ) == false )
                    return DevCommandFailure::invalidArguments();
                const optional<bool> wanted = bHasWant ? optional<bool>{ bValue } : optional<bool>{};
                return bHasID ? runCharacterGod( hashed_string( listArgument[0] ), wanted ) : runPlayerGod( wanted );
            }
        };
    } // namespace

    SW_DEV_COMMAND( CheatGod, "cheat.god", "cheat.god [character] [on|off]", "Toggle invulnerability (health never goes down) on the player bodies, or on every individual of a character",
                    &CharacterDebugDevCommandsInternal::runGod );
} // namespace sw
