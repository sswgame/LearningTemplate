/**
 * @file EditorTestWorkspace.h
 * @brief 에디터 테스트가 함께 쓰는 되돌리기 한도 · 편집 알림 창구 · 미리보기 선택 준비 · 맡김 칸 대역입니다.
 */
#pragma once
#include "Core/Container/map.h"

#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditorUndoHistorySubsystem.h"

#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    /** @brief 호스트 맡김 칸의 테스트 대역입니다(`ModuleStateTable` 와 같은 동작). */
    class FakeModuleStateTable final : public IModuleStateTable
    {
    public:
        void               store( string_view key, vector<uint8>&& bytes ) override { _storedMap[string( key )] = std::move( bytes ); }
        [[nodiscard]] bool take( string_view key, vector<uint8>& outBytes ) override
        {
            const auto it = _storedMap.find( string( key ) );
            if ( it == _storedMap.end() )
                return false;
            outBytes = std::move( it->second );
            _storedMap.erase( it );
            return true;
        }
        size_t getStoredCount() const { return _storedMap.size(); }

    private:
        map<string, vector<uint8>> _storedMap;
    };

    /** @brief 에디터 테스트의 작업 공간 준비입니다. */
    struct EditorTestWorkspace
    {
        /** @brief 에디터 설정 값의 되돌리기 한도입니다. */
        [[nodiscard]] static UndoBufferLimit makeUndoLimit()
        {
            return editor::EditorUndoHistorySubsystem::makeConfiguredLimit( editor::EditorSubsystem::getSubsystem<editor::EditorToolDefaults>() );
        }

        /** @brief 편집 알림을 받아 버리는 창구입니다(문서 패널 대신 — 상태가 없어 테스트 사이에 새지 않는다). */
        [[nodiscard]] static const editor::DocumentEditRecorder& getIgnoredRecorder()
        {
            static const editor::DocumentEditRecorder s_recorder{ SW_DELEGATE_LAMBDA( editor::DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) };
            return s_recorder;
        }

        /**
         * @brief 미리보기 씬을 만들어 선택을 그 씬과 지역 스택에 묶고 @p body( manager, selection, stack ) 를 부릅니다.
         * @details 헤드리스 셸에는 활성 씬이 없다. 기록은 메인 스택 · 메인 씬 dirty 로 새지 않는다. 선택이 먼저 사라지고 씬을 마지막에 없앤다.
         */
        template <typename Body>
        static void runWithPreviewSelection( string_view sceneName, Body&& body )
        {
            SW_REQUIRE_NOT_NULL( editor::EditorSubsystem::findEditorScope() );
            SceneSubsystem* pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
            SW_REQUIRE_NOT_NULL( pSceneManager );
            Scene* pScene = pSceneManager->createPreviewScene( sceneName );
            SW_REQUIRE_NOT_NULL( pScene );

            CommandStack stack{
                UndoBufferLimit{ 128u, 1ull << 20 }
            };
            {
                editor::EditorSelectionSubsystem selection;
                selection.linkPreviewScope( *pScene, stack );
                body( *pScene->getObjectManager(), selection, stack );
            }
            SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pScene ) );
        }
    };
} // namespace sw::test
