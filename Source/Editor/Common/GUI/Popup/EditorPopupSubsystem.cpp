#include "pch.h"

#include "Editor/Common/GUI/Popup/EditorPopupSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Editor/Common/GUI/EditorPopup.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    EditorPopupSubsystem& EditorPopupSubsystem::getInEditorScope()
    {
        return editor::getSubsystem<EditorPopupSubsystem>();
    }

    EditorPopup* EditorPopupSubsystem::findPopup( string_view id )
    {
        syncWithRegistry();

        for ( EditorPopupEntry& entry : _listPopup )
        {
            if ( entry._id == id && entry._pInstance != nullptr )
                return entry._pInstance.get();
        }
        return nullptr;
    }

    void EditorPopupSubsystem::openPopup( string_view id )
    {
        EditorPopup* pPopup = findPopup( id );
        if ( pPopup != nullptr )
            pPopup->open();
    }

    void EditorPopupSubsystem::closePopup( string_view id )
    {
        EditorPopup* pPopup = findPopup( id );
        if ( pPopup != nullptr )
            pPopup->close();
    }

    void EditorPopupSubsystem::togglePopup( string_view id )
    {
        EditorPopup* pPopup = findPopup( id );
        if ( pPopup != nullptr )
            pPopup->toggle();
    }

    bool EditorPopupSubsystem::isPopupOpen( string_view id ) const
    {
        for ( const EditorPopupEntry& entry : _listPopup )
        {
            if ( entry._id == id && entry._pInstance != nullptr )
                return entry._pInstance->isOpen();
        }
        return false;
    }

    void EditorPopupSubsystem::drawOpenPopups()
    {
        syncWithRegistry();

        for ( EditorPopupEntry& entry : _listPopup )
        {
            if ( entry._pInstance != nullptr && entry._pInstance->isOpen() )
                entry._pInstance->draw();
        }
    }

    void EditorPopupSubsystem::registerDefaultPopups()
    {
        syncWithRegistry();
    }

    void EditorPopupSubsystem::syncWithRegistry()
    {
        using PopupRegistry                         = NamedEntryRegistry<EditorPopupRegistration>;
        const EditorExtensionRegistrationList& list = PopupRegistry::getList();
        if ( list.getGeneration() == _syncedGeneration )
            return;
        _syncedGeneration = list.getGeneration();

        VectorUtil::removeIf( _listPopup, []( const EditorPopupEntry& entry )
        { return PopupRegistry::find( entry._id ) != entry._pRegistration; } );
        for ( uint32 index = 0; index < PopupRegistry::getCount(); ++index )
        {
            const EditorPopupRegistration& registration = PopupRegistry::getAt( index );
            if ( VectorUtil::findBy<&EditorPopupEntry::_pRegistration>( _listPopup, &registration ) != nullptr )
                continue;
            unique_ptr<EditorPopup> pPopup = registration._pCreate();
            if ( pPopup == nullptr )
                continue;
            const string popupID = string{ pPopup->getPopupID() };
            if ( VectorUtil::findBy<&EditorPopupEntry::_id>( _listPopup, popupID ) != nullptr )
            {
                // Reject: 언리얼 탭 스포너 · Godot 에디터 플러그인처럼 먼저 것을 둔다. 팝업은 에디터 안에서만 쓰여 멈출 까닭이 없다.
                reportRegistrationRejected( RegistrationResult::DuplicateName, "Editor popup", popupID, nullptr, DuplicateNamePolicy::Reject );
                continue;
            }
            EditorPopupEntry entry;
            entry._id            = popupID;
            entry._pInstance     = std::move( pPopup );
            entry._pRegistration = &registration;
            _listPopup.push_back( std::move( entry ) );
        }
    }

    void EditorPopupSubsystem::clear()
    {
        _listPopup.clear();
        _syncedGeneration = constant::invalid_index::kUint32;
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_EDITOR_EXTENSION_KIND( EditorPopupRegistration )
} // namespace sw::editor
