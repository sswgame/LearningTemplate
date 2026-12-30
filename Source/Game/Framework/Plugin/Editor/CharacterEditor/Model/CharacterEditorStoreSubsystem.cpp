#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorStoreSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/UserDataPath.h"

#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/System/Config/GameSelection.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/UserAppearancePresetStore.h"

namespace sw::editor
{
    namespace
    {
        struct CharacterEditorStoreSubsystemInternal
        {
            static constexpr const utf8* kThumbnailSlotPrefix = "charactereditor/thumb.";

            /** @brief 버전 관리 단계 다음 · 패널 앞 - 패널이 이번 프레임에 끝난 읽기 결과를 그린다. */
            static void pollCompletions()
            {
                CharacterEditorStoreSubsystem* const pStore = editor::EditorSubsystem::findSubsystem<CharacterEditorStoreSubsystem>();
                if ( pStore != nullptr )
                    pStore->getChannel().update();
            }
        };
    } // namespace

    SubsystemInitResult CharacterEditorStoreSubsystem::initializeSubsystem()
    {
        const expected<void> opened = _channel.open( GameSelection::getName(), *LocalStoreLocation::tryUnderUserData( kFolder ), nullptr );
        if ( opened.has_value() == false ) // 자리는 상수라 늘 풀린다
        {
            SW_LOG_ERROR_ID( "CharacterEditorStoreSubsystem.CharacterEditorStoreSubsystem", "Character editor local store could not open: %#", opened.error() );
            return SubsystemInitResult::Failed;
        }
        return SubsystemInitResult::Succeeded;
    }

    void CharacterEditorStoreSubsystem::shutdownSubsystem()
    {
        _channel.flush();
        _channel.close();
    }

    string CharacterEditorStoreSubsystem::makeThumbnailSlot( const UserAppearancePresetStore& store, string_view presetName )
    {
        const vector<UserAppearancePresetRecord>& listPreset = store.getPresets();
        const UserAppearancePresetRecord*         pPreset    = store.findPresetByName( presetName );
        if ( pPreset != nullptr && pPreset->_thumbnailSlot.empty() == false )
            return pPreset->_thumbnailSlot;
        // 프리셋 수 + 1 개의 번호 가운데 하나는 반드시 비어 있다.
        return EditorNaming::makeNumbered( CharacterEditorStoreSubsystemInternal::kThumbnailSlotPrefix, "", 0, [&listPreset]( string_view slot )
        {
            return ContainerUtil::containsIf( listPreset, [slot]( const UserAppearancePresetRecord& preset )
            { return string_view( preset._thumbnailSlot.c_str() ) == slot; } );
        } );
    }

    SW_EDITOR_SUBSYSTEM( CharacterEditorStoreSubsystem );
    SW_EDITOR_REGISTER( EditorFrameStepRegistration, CharacterEditorStoreSubsystem, { "charactereditor.localStore", EditorFrameStepOrder::kSourceControl + 50 },
                        &CharacterEditorStoreSubsystemInternal::pollCompletions );
} // namespace sw::editor
