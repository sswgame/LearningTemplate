#include "pch.h"

#include "GameFramework/Plugin/Editor/CharacterEditor/Model/CharacterEditorStoreSubsystem.h"

#include "Core/Foundation/Constants.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Config/GameSelection.h"

#include "GameFramework/Runtime/Gameplay/Appearance/UserAppearancePresetStore.h"

namespace sw::editor
{
    namespace
    {
        struct CharacterEditorStoreSubsystemInternal
        {
            static constexpr const utf8* kThumbnailSlotPrefix = "charactereditor/thumb.";

            /** @brief 에셋 감시 다음 · 패널 앞 - 패널이 이번 프레임에 끝난 읽기 결과를 그린다. */
            static void pollCompletions( EditorContext& context )
            {
                (void)context;
                CharacterEditorStoreSubsystem* const pStore = editor::findSubsystem<CharacterEditorStoreSubsystem>();
                if ( pStore != nullptr )
                    pStore->getChannel().update();
            }
        };
    } // namespace

    SubsystemInitResult CharacterEditorStoreSubsystem::initializeSubsystem()
    {
        if ( const expected<void> opened = _channel.open( GameSelection::getName(), *LocalStoreLocation::tryUnderUserData( kDirectory ), nullptr ); opened.has_value() == false ) // 자리는 상수라 늘 풀린다
        {
            SW_LOG_ERROR_ID( "CharacterEditorStoreSubsystem.CharacterEditorStoreSubsystem", "Character editor local store could not open: %# (%#)", opened.error().message(), opened.error().detail() );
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
        for ( uint32 number = 0;; ++number )
        {
            fixed_string<constant::buffer::kMax64> slot;
            formatstring( slot.data(), slot.capacity(), "%#%#", CharacterEditorStoreSubsystemInternal::kThumbnailSlotPrefix, number );
            bool bTaken = false;
            for ( const UserAppearancePresetRecord& preset : listPreset )
                bTaken = bTaken || string_view( preset._thumbnailSlot.c_str() ) == string_view( slot.c_str() );
            if ( bTaken == false )
                return string{ slot.c_str() };
        }
    }

    SW_EDITOR_SUBSYSTEM( CharacterEditorStoreSubsystem, 300 );
    SW_EDITOR_FRAME_STEP( CharacterEditorStoreSubsystem, "charactereditor.localStore", EditorFrameStepOrder::kAssetReload + 50, &CharacterEditorStoreSubsystemInternal::pollCompletions );
} // namespace sw::editor
