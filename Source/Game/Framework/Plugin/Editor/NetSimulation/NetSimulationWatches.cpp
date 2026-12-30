#include "pch.h"

#include "Core/Base/StdHeaders.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/NetSimulationEditorSubsystem.h"

// 한 프로세스 재생의 자동화 감시 값(`Editor.NetSimulation*`) — 에디터 시나리오(`dev/editor/automation/engine/editor/net_sim.scenario.xml`)가 세션(에디터 서브시스템)을 읽는다.
// 세션이 돌지 않으면 값을 내지 않는다(0 으로 지어내지 않는다) — 단, 돌고 있는지 묻는 `Editor.NetSimulationRunning` 은 0 · 1 이다.

namespace sw::editor
{
    namespace
    {
        struct NetSimulationWatchesInternal
        {
            /** @brief 돌고 있는 한 프로세스 재생 세션입니다(에디터 서브시스템이 없거나 돌지 않으면 nullptr). */
            static const NetSimulationEditorSubsystem* findRunningSession()
            {
                const NetSimulationEditorSubsystem* pSession = editor::EditorSubsystem::findSubsystem<NetSimulationEditorSubsystem>();
                return pSession != nullptr && pSession->isRunning() ? pSession : nullptr;
            }

            [[nodiscard]] static bool tryGetRunning( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = findRunningSession() != nullptr ? 1.0 : 0.0;
                return true;
            }

            /** @brief 돌고 있는 세션의 값 하나를 냅니다. 세션이 돌지 않으면 값을 내지 않습니다. 값은 `Read` 가 세션에서 얻는다(람다 대신 함수 인자로 받아 감시 값 등록이 함수 포인터를 그대로 쓴다). */
            template <float64 ( *Read )( const NetSimulationEditorSubsystem& )>
            [[nodiscard]] static bool tryGetSessionNumber( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const NetSimulationEditorSubsystem* pSession = findRunningSession();
                if ( pSession == nullptr )
                    return false;
                outValue = Read( *pSession );
                return true;
            }

            /** @brief 서버 하나와 살아 있는 클라이언트의 합입니다. */
            static float64 getWorldCount( const NetSimulationEditorSubsystem& session ) { return static_cast<float64>( 1 + session.getHarness()->getClientCount() ); }
            static float64 getInputFocus( const NetSimulationEditorSubsystem& session ) { return static_cast<float64>( session.getInputFocus() ); }
            static float64 getViewportCount( const NetSimulationEditorSubsystem& session ) { return static_cast<float64>( session.getViewportCount() ); }

            /**
             * @brief 질의의 `target`(월드 번호)과 비지 않은 `key` 를 읽어 돌고 있는 세션의 그 월드를 찾습니다. 못 찾으면 이유를 @p outValue 글로 적고 nullptr 입니다.
             * @param pKeyMeaning 오류 글에 쓸 `key` 의 뜻입니다.
             */
            static NetSimulationWorld* findQueryWorld( const AutomationWatchQuery& query, const utf8* pKeyMeaning, AutomationWatchValue& outValue, int32& outWorldIndex )
            {
                if ( StringUtil::parseInt( query._target, outWorldIndex ) == false || query._key.empty() )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "target must be the world number and key the %#", pKeyMeaning );
                    outValue.setText( textBuilder.view() );
                    return nullptr;
                }
                const NetSimulationEditorSubsystem* pSession = findRunningSession();
                NetSimulationHarness*               pHarness = pSession != nullptr ? pSession->getHarness() : nullptr;
                if ( pHarness == nullptr )
                {
                    outValue.setText( "no one-process play session is running" );
                    return nullptr;
                }
                NetSimulationWorld* pWorld = pHarness->findWorld( outWorldIndex );
                if ( pWorld == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "no world %#", outWorldIndex );
                    outValue.setText( textBuilder.view() );
                }
                return pWorld;
            }

            /**
             * @brief `target` = 월드 번호(0 서버, N 클라이언트), `key` = 오브젝트 이름으로 그 월드 씬의 오브젝트 위치 한 축을 냅니다.
             * @details 세션이 돌지 않거나 · 월드나 오브젝트가 없거나 · 인자가 맞지 않으면 값을 내지 않고 이유를 글로 적는다(0 으로 지어내지 않는다).
             *          게임을 가리지 않는다 — 월드마다 같은 이름의 오브젝트가 같은 곳에 있는지 보는 데 쓴다(본보기 게임의 아바타 `Avatar1`).
             */
            [[nodiscard]] static bool tryGetObjectAxis( const AutomationWatchQuery& query, AutomationWatchValue& outValue, bool bX )
            {
                int32                     worldIndex = 0;
                NetSimulationWorld* const pWorld     = findQueryWorld( query, "object name", outValue, worldIndex );
                if ( pWorld == nullptr )
                    return false;
                const expected<GameObject*> found = AutomationTarget::find( &pWorld->getObjectManager(), query._key );
                if ( found.has_value() == false || ( *found )->getPrimarySceneComponent() == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    if ( found.has_value() == false )
                        textBuilder.appendFormat( "world %#: %#", worldIndex, found.error() );
                    else
                        textBuilder.appendFormat( "'%#' in world %# has no scene component", string( query._key ), worldIndex );
                    outValue.setText( textBuilder.view() );
                    return false;
                }
                const float3 position = ( *found )->getPrimarySceneComponent()->getWorldPosition();
                outValue.setNumber( bX ? position._x : position._z );
                return true;
            }

            /** @brief `target` = 월드 번호, `key` = 게임이 정한 값 이름으로 그 월드 세션의 값을 냅니다(`INetSimulationSession::readValue`). */
            [[nodiscard]] static bool tryGetSessionValue( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                int32                     worldIndex = 0;
                NetSimulationWorld* const pWorld     = findQueryWorld( query, "value name", outValue, worldIndex );
                if ( pWorld == nullptr )
                    return false;
                const INetSimulationSession* pGame = pWorld->getSession();
                if ( pGame == nullptr || pGame->readValue( query._key, outValue ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "world %# has no value '%#'", worldIndex, string( query._key ) );
                    outValue.setText( textBuilder.view() );
                    return false;
                }
                return true;
            }

            /** @brief `netsim.start <clients> <game name>` — 게임 목록에서 이름으로 골라 시작합니다. 창의 콤보를 누르지 않고 시나리오가 게임을 고릅니다. 첫 클라이언트가 입력을 받습니다(창의 시작 단추와 같다). */
            static DevCommandResult runStart( const vector<string>& listArgument )
            {
                int32 clientCount = 0;
                if ( StringUtil::parseInt( listArgument.front(), clientCount ) == false )
                    return DevCommandFailure::invalidArguments();
                NetSimulationEditorSubsystem::Desc settings;
                settings._clientCount                 = clientCount;
                settings._gameName                    = StringUtil::join( span<const string>( listArgument ).subspan( 1 ), " " );
                NetSimulationEditorSubsystem& session = editor::EditorSubsystem::getSubsystem<NetSimulationEditorSubsystem>();
                const expected<void>          started = session.start( settings );
                if ( started.has_value() == false )
                    return DevCommandFailure::makeFormat( "netsim.start: %#", started.error() );
                return DevCommandReply::okFormat( "netsim.start: %# with %# client(s)", settings._gameName, clientCount );
            }

            /** @brief `netsim.act <world> <action> <argument>` — 그 월드의 게임 세션에 동작을 시킵니다(`INetSimulationSession::runAction`). */
            static DevCommandResult runAct( const vector<string>& listArgument )
            {
                int32 worldIndex = 0;
                if ( StringUtil::parseInt( listArgument[0], worldIndex ) == false )
                    return DevCommandFailure::invalidArguments();
                const NetSimulationEditorSubsystem* pSession = findRunningSession();
                NetSimulationHarness*               pHarness = pSession != nullptr ? pSession->getHarness() : nullptr;
                NetSimulationWorld*                 pWorld   = pHarness != nullptr ? pHarness->findWorld( worldIndex ) : nullptr;
                INetSimulationSession*              pGame    = pWorld != nullptr ? pWorld->getSession() : nullptr;
                if ( pGame == nullptr || pGame->runAction( listArgument[1], listArgument[2] ) == false )
                    return DevCommandFailure::makeFormat( "netsim.act: world %# did not run '%# %#'", worldIndex, listArgument[1], listArgument[2] );
                return DevCommandReply::okFormat( "netsim.act: world %# ran '%# %#'", worldIndex, listArgument[1], listArgument[2] );
            }

            /** @brief `netsim.addclient` — 돌고 있는 세션에 클라이언트 하나를 늦게 붙입니다(늦은 참가 시나리오). 입력 초점은 그대로 둔다. */
            static DevCommandResult runAddClient( const vector<string>& /*listArgument*/ )
            {
                NetSimulationEditorSubsystem* pSession = editor::EditorSubsystem::findSubsystem<NetSimulationEditorSubsystem>();
                if ( pSession == nullptr || pSession->isRunning() == false )
                    return DevCommandFailure::make( "netsim.addclient: no in-process play session is running" );
                const expected<int32> client = pSession->addClient();
                if ( client.has_value() == false )
                    return DevCommandFailure::makeFormat( "netsim.addclient: %#", client.error() );
                return DevCommandReply::okFormat( "netsim.addclient: client world %# joined", *client );
            }

            [[nodiscard]] static bool tryGetObjectX( const AutomationWatchQuery& query, AutomationWatchValue& outValue ) { return tryGetObjectAxis( query, outValue, true ); }
            [[nodiscard]] static bool tryGetObjectZ( const AutomationWatchQuery& query, AutomationWatchValue& outValue ) { return tryGetObjectAxis( query, outValue, false ); }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorNetSimulationRunning, "Editor.NetSimulationRunning", "1 while the In process tab runs a one-process play session", &NetSimulationWatchesInternal::tryGetRunning, Simulation );
    SW_AUTOMATION_WATCH( editorNetSimulationWorldCount, "Editor.NetSimulationWorldCount", "Worlds of the one-process play session: the server plus the live clients", &NetSimulationWatchesInternal::tryGetSessionNumber<&NetSimulationWatchesInternal::getWorldCount>, Simulation );
    SW_AUTOMATION_WATCH( editorNetSimulationInputFocus, "Editor.NetSimulationInputFocus", "World that takes the human input in the one-process play session (0 server, N client, -1 none)",
                         &NetSimulationWatchesInternal::tryGetSessionNumber<&NetSimulationWatchesInternal::getInputFocus>, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorNetSimulationObjectX, "Editor.NetSimulationObjectX", "X of an object of one world of the one-process play session (target = world number, key = object name)",
                               &NetSimulationWatchesInternal::tryGetObjectX, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorNetSimulationObjectZ, "Editor.NetSimulationObjectZ", "Z of an object of one world of the one-process play session (target = world number, key = object name)",
                               &NetSimulationWatchesInternal::tryGetObjectZ, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorNetSimulationValue, "Editor.NetSimulationValue", "Value a game exposes for one world of the one-process play session (target = world number, key = value name)",
                               &NetSimulationWatchesInternal::tryGetSessionValue, true, true, Simulation );
    SW_DEV_COMMAND( NetSimulationAct, "netsim.act", "netsim.act <world> <action> <argument>", "Ask the game session of one world of the one-process play session to do an action (names are the game's)", &NetSimulationWatchesInternal::runAct );
    SW_DEV_COMMAND( NetSimulationAddClient, "netsim.addclient", "netsim.addclient", "Join one more client world to the running one-process play session (late join)", &NetSimulationWatchesInternal::runAddClient );
    SW_DEV_COMMAND( NetSimulationStart, "netsim.start", "netsim.start <clients> <game name...>", "Start the one-process play session of a registered game (the In process tab must stay visible for it to run)", &NetSimulationWatchesInternal::runStart );
    SW_AUTOMATION_WATCH( editorNetSimulationViewportCount, "Editor.NetSimulationViewportCount", "Worlds of the one-process play session whose preview viewport the tab has drawn at least once",
                         &NetSimulationWatchesInternal::tryGetSessionNumber<&NetSimulationWatchesInternal::getViewportCount>, Simulation );
} // namespace sw::editor
