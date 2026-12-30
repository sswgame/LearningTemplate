#include "pch.h"

#include "Core/Time/MonotonicClock.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"

// 되돌리기 기록이 리로드 · 백엔드 교체를 넘는지(데이터 단계 + 맡김 칸) 확인한다 — 기록을 바이트로 썼다 새 스택에 읽어 되돌린다.
namespace sw::editor
{
    SW_TEST_FILE_BEGIN( EditorUndoSelfTests )

    namespace
    {
        struct EditorUndoSelfTestsInternal
        {
            /**
             * @brief 오브젝트 이름 바꾸기를 기록하고, 메인 스택을 바이트로 써서 새 스택에 읽은 뒤 그 스택으로 되돌리면 이름이 돌아오는지 봅니다.
             * @details 단계가 코드(델리게이트)였다면 새 스택에는 실행할 것이 없다. 데이터 단계라 이름 해시로 처리기를 찾아 같은 오브젝트에 쓴다.
             */
            static test::TestStep runHistorySurvivesHandoff( test::TestStepContext& context )
            {
                Scene* const pScene = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getActiveScene();
                if ( context.expect( pScene != nullptr && pScene->getObjectManager() != nullptr, "there is no active scene to edit" ) == false )
                    return test::TestStep::Done;
                GameObjectManager& manager = *pScene->getObjectManager();
                GameObject* const  pObject = manager.createGameObject( hashed_string( "UndoHandoffProbe" ) );
                if ( context.expect( pObject != nullptr, "the probe object could not be created" ) == false )
                    return test::TestStep::Done;

                {
                    // 기록은 거래가 닫힐 때 스택에 오른다 — 스택을 쓰기 전에 닫는다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다).
                    EditorTransaction              transaction;
                    const expected<ObjectSnapshot> before = EditorTransaction::captureSnapshot( pObject );
                    pObject->setName( hashed_string( "UndoHandoffProbeRenamed" ) );
                    transaction.recordModify( pObject, before, EditorTransaction::captureSnapshot( pObject ), "Rename Probe" );
                }

                CommandStack& stack = editor::EditorSubsystem::getSubsystem<CommandStack>();
                Archive       written;
                stack.save( written );
                Archive      reread( written.getData(), written.getSize() );
                CommandStack resumed{ sw::test::EditorTestWorkspace::makeUndoLimit() };
                (void)context.expect( resumed.load( reread ), "the saved undo history could not be read back" );
                (void)context.expect( resumed.getCommandCount() == stack.getCommandCount(), "the resumed history has a different number of commands" );
                resumed.undo();
                (void)context.expect( pObject->getName() == hashed_string( "UndoHandoffProbe" ), "undo from the resumed history did not restore the name" );
                resumed.redo();
                (void)context.expect( pObject->getName() == hashed_string( "UndoHandoffProbeRenamed" ), "redo from the resumed history did not apply the name" );

                // 호스트가 맡김 칸을 모듈에 넘겼는지 — 없으면 리로드 사이에 기록이 사라진다(모듈 서비스 범위는 고른 것만 건다).
                (void)context.expect( editor::EditorSubsystem::findSubsystem<IModuleStateTable>() != nullptr, "the host state store is not reachable from the editor module" );

                stack.clear();
                manager.destroyGameObject( pObject );
                return test::TestStep::Done;
            }

            /**
             * @brief 찍지 못한 스냅샷(오류)으로 기록하면 단계는 없지만 씬은 미저장이 되는지 봅니다.
             * @details 결함이면 되돌리기도 미저장도 남지 않는다. 저장하지 않고 닫으면 편집이 사라진다.
             */
            static test::TestStep runUncapturedSnapshotMarksUnsaved( test::TestStepContext& context )
            {
                Scene* const pScene = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getActiveScene();
                if ( context.expect( pScene != nullptr && pScene->getObjectManager() != nullptr, "there is no active scene to edit" ) == false )
                    return test::TestStep::Done;
                GameObjectManager& manager = *pScene->getObjectManager();
                GameObject* const  pObject = manager.createGameObject( hashed_string( "UndoUncapturedProbe" ) );
                if ( context.expect( pObject != nullptr, "the probe object could not be created" ) == false )
                    return test::TestStep::Done;
                (void)context.expect( EditorTransaction::captureSnapshot( pObject ).has_value(), "a live object did not capture a snapshot" );
                (void)context.expect( EditorTransaction::captureSnapshot( nullptr ).has_value() == false, "a missing object captured a snapshot" );

                EditorSceneSessionSubsystem& sceneSession   = editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>();
                CommandStack&             stack       = editor::EditorSubsystem::getSubsystem<CommandStack>();
                const bool                bWasUnsaved = sceneSession.isSceneUnsaved();
                sceneSession.markSceneSaved();
                const size_t commandCount = stack.getCommandCount();
                {
                    EditorTransaction              transaction;
                    const expected<ObjectSnapshot> uncaptured = unexpected( Error{ Error::Type::InvalidArgument, "uncaptured probe" } );
                    transaction.recordModify( pObject, uncaptured, uncaptured, "Uncaptured Probe" );
                }
                (void)context.expect( stack.getCommandCount() == commandCount, "an uncaptured snapshot pushed an undo step" );
                (void)context.expect( sceneSession.isSceneUnsaved(), "an edit with an uncaptured snapshot left the scene saved" );

                manager.destroyGameObject( pObject );
                if ( bWasUnsaved == false )
                    sceneSession.markSceneSaved();
                return test::TestStep::Done;
            }

            /**
             * @brief 되돌리기 스냅샷 한 장(편집마다 전 · 후 두 번 찍는다)의 XML 직렬화 비용을 잽니다. 판정 없이 값만 로그로 남기고 문턱은 통합이 정한다.
             * @details 편집 한 번은 이 값의 두 배다(`EditorTransaction::modify`). 빈 오브젝트라 직렬화기 고정 비용의 바닥값이다.
             */
            static test::TestStep runSnapshotCaptureCost( test::TestStepContext& context )
            {
                Scene* const pScene = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getActiveScene();
                if ( context.expect( pScene != nullptr && pScene->getObjectManager() != nullptr, "there is no active scene to edit" ) == false )
                    return test::TestStep::Done;
                GameObjectManager& manager = *pScene->getObjectManager();
                GameObject* const  pObject = manager.createGameObject( hashed_string( "UndoCaptureCostProbe" ) );
                if ( context.expect( pObject != nullptr, "the probe object could not be created" ) == false )
                    return test::TestStep::Done;

                static constexpr uint32 kRepeatCount = 200;
                uint64                  xmlBytes     = 0;
                const Stopwatch         watch;
                for ( uint32 round = 0; round < kRepeatCount; ++round )
                {
                    const expected<ObjectSnapshot> snapshot = EditorTransaction::captureSnapshot( pObject );
                    if ( context.expect( snapshot.has_value(), "a live object did not capture a snapshot" ) == false )
                        break;
                    xmlBytes = snapshot->_xml.size();
                }
                SW_LOG_INFO_ID( "UndoSelfTests.SnapshotCaptureCost", "undo snapshot of an empty object: %# ns per capture, %# bytes of XML", watch.getElapsed().toNanoseconds() / kRepeatCount,
                                xmlBytes );

                manager.destroyGameObject( pObject );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_EDITOR_SELF_TEST( undo, snapshotCaptureCost, &EditorUndoSelfTestsInternal::runSnapshotCaptureCost )
    SW_EDITOR_SELF_TEST( undo, historySurvivesHandoff, &EditorUndoSelfTestsInternal::runHistorySurvivesHandoff )
    SW_EDITOR_SELF_TEST( undo, uncapturedSnapshotMarksUnsaved, &EditorUndoSelfTestsInternal::runUncapturedSnapshotMarksUnsaved )

    SW_TEST_FILE_END()
} // namespace sw::editor
