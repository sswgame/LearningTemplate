#include "pch.h"

#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw::editor
{
    EditorExtensionHostSubsystem::EditorExtensionHostSubsystem( SubsystemCollection& scope )
        : _scope{ scope }
        , _listEntry{}
        , _syncedGeneration{ 0 }
    {
    }

    EditorExtensionHostSubsystem::~EditorExtensionHostSubsystem()
    {
        releaseAll();
    }

    void EditorExtensionHostSubsystem::syncWithRegistry()
    {
        using SubsystemRegistry                     = NamedEntryRegistry<EditorSubsystemRegistration>;
        const EditorExtensionRegistrationList& list = SubsystemRegistry::getList();
        if ( list.getGeneration() == _syncedGeneration )
            return;
        _syncedGeneration = list.getGeneration();

        // 1) 등록 목록에서 사라진 항목의 인스턴스를 종료한다(모듈을 내리기 전 — 줄이 빠진 그 자리에서 불린다)
        for ( size_t index = _listEntry.size(); index-- > 0; )
        {
            if ( SubsystemRegistry::find( _listEntry[index]._pRegistration->_pID ) != _listEntry[index]._pRegistration )
                releaseAt( index );
        }
        // 2) 새 줄은 만들어 초기화한 뒤 범위에 건다(등록 순서대로 — 내릴 때는 역순)
        for ( uint32 index = 0; index < SubsystemRegistry::getCount(); ++index )
        {
            const EditorSubsystemRegistration& registration = SubsystemRegistry::getAt( index );
            bool                               bExisting    = false;
            for ( const Entry& entry : _listEntry )
            {
                bExisting = bExisting || entry._pRegistration == &registration;
            }
            if ( bExisting )
                continue;

            unique_ptr<EditorSubsystem> pSubsystem = registration._pCreate();
            if ( pSubsystem == nullptr )
                continue;
            if ( pSubsystem->initializeSubsystem() == SubsystemInitResult::Failed )
            {
                SW_LOG_ERROR_ID( "EditorExtensionHostSubsystem.ExtensionEditorSubsystemFailed", "Extension editor subsystem '%#' failed to initialize", registration._pID );
                continue;
            }
            if ( registration._pRegister( _scope, *pSubsystem ) == false )
            {
                SW_LOG_ERROR_ID( "EditorExtensionHostSubsystem.ExtensionEditorSubsystemAlready", "Extension editor subsystem '%#' is already bound in the editor scope - two modules contribute one type", registration._pID );
                pSubsystem->shutdownSubsystem();
                continue;
            }
            _listEntry.push_back( Entry{ &registration, std::move( pSubsystem ) } );
        }
    }

    void EditorExtensionHostSubsystem::releaseAll()
    {
        for ( size_t index = _listEntry.size(); index-- > 0; )
        {
            releaseAt( index );
        }
        _syncedGeneration = 0; // 다음 sync 가 다시 만든다
    }

    void EditorExtensionHostSubsystem::resetToFreshEditor()
    {
        for ( size_t index = _listEntry.size(); index-- > 0; )
        {
            _listEntry[index]._pSubsystem->resetToFreshEditor();
        }
    }

    void EditorExtensionHostSubsystem::releaseAt( size_t index )
    {
        Entry& entry = _listEntry[index];
        // 범위에서 먼저 풀어 종료 중인 서브시스템을 아무도 찾지 못하게 한다. 등록 항목의 함수는 아직 올라와 있는 모듈 안에 있다(언로드 직전에 부른다).
        entry._pRegistration->_pUnregister( _scope );
        entry._pSubsystem->shutdownSubsystem();
        VectorUtil::removeAt( _listEntry, index );
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_EDITOR_EXTENSION_KIND( EditorSubsystemRegistration )
} // namespace sw::editor
