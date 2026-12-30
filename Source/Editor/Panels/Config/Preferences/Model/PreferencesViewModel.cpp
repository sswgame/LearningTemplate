#include "pch.h"

#include "Editor/Panels/Config/Preferences/Model/PreferencesViewModel.h"

#include "Core/Time/MonotonicClock.h"

#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"
#include "Editor/Base/Workspace/Undo/EditorUndoHistorySubsystem.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"

#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 검색어에 맞는 프로퍼티가 섹션에 하나라도 있으면 true 입니다. 검색어가 없으면 늘 true 입니다. */
        bool matchesFilter( const EditorPreferencesRegistration& registration, const utf8* pFilterText )
        {
            const EditorListFilter filter{ pFilterText };
            if ( filter.isActive() == false )
                return true;
            if ( filter.matches( registration._pLabel ) )
                return true;
            if ( registration._pfnGetType() == nullptr )
                return false; // 그리기 함수 쪽은 이름으로만 찾는다
            vector<PropertyGridGroup> listGroup;
            PropertyGridLayout::collectPropertyGroups( *registration._pfnGetType(), {}, filter, listGroup );
            return listGroup.empty() == false;
        }
    } // namespace

    PreferencesViewModel::PreferencesViewModel( Delegate<EditInteraction()> readInteraction )
        : PreferencesViewModel{ std::move( readInteraction ), SW_DELEGATE_FUNCTION( SaveDelegate, EditorPreferencesStore::saveOpened ) }
    {
    }

    PreferencesViewModel::PreferencesViewModel( Delegate<EditInteraction()> readInteraction, SaveDelegate save )
        : _pStack{ make_unique<CommandStack>( EditorUndoHistorySubsystem::makeConfiguredLimit( editor::EditorSubsystem::getSubsystem<EditorToolDefaults>() ) ) }
        , _pHistory{ make_unique<EditSnapshotHistory<string>>( *_pStack ) }
        , _save{ std::move( save ) }
        , _listVisibleSection{}
        , _sectionFilterText{}
        , _sectionListGeneration{ 0 }
        , _sectionTypeGeneration{ 0 }
        , _bSectionListBuilt{ SW_FALSE }
        , _bModifiedOnly{ SW_FALSE }
        , _pSelected{ nullptr }
        , _pendingSaveTime{}
    {
        _pHistory->bindBaseline( std::move( readInteraction ) );
    }

    PreferencesViewModel::~PreferencesViewModel() = default;

    const vector<const EditorPreferencesRegistration*>& PreferencesViewModel::refreshVisibleSections( const utf8* pFilterText )
    {
        using PreferencesRegistry      = NamedEntryRegistry<EditorPreferencesRegistration>;
        const uint32 listGeneration    = PreferencesRegistry::getList().getGeneration();
        const uint32 typeGeneration    = TypeRegistry::getGeneration();
        const bool   bSameAsLastBuild  = _bSectionListBuilt && _sectionListGeneration == listGeneration && _sectionTypeGeneration == typeGeneration;
        const bool   bListStillCurrent = bSameAsLastBuild && _sectionFilterText == pFilterText;
        if ( bListStillCurrent )
            return _listVisibleSection;

        // 검색 글이 있으면 섹션마다 프로퍼티 묶음을 지어 본다 — 매 프레임 하면 섹션 수만큼 묶음을 짓는다.
        _listVisibleSection.clear();
        bool bSelectedVisible = false;
        for ( uint32 index = 0; index < PreferencesRegistry::getCount(); ++index )
        {
            const EditorPreferencesRegistration& registration = PreferencesRegistry::getAt( index );
            if ( matchesFilter( registration, pFilterText ) == false )
                continue;
            _listVisibleSection.push_back( &registration );
            bSelectedVisible = bSelectedVisible || _pSelected == &registration;
        }
        // 등록 세대가 바뀌면 고른 섹션이 모듈과 함께 내려갔을 수 있다 — 목록에 남은 항목만 고른 채로 둔다(풀린 주소를 들지 않는다).
        if ( bSelectedVisible == false )
        {
            _pSelected = _listVisibleSection.empty() ? nullptr : _listVisibleSection.front();
            syncHistorySource();
        }
        _sectionFilterText     = pFilterText;
        _sectionListGeneration = listGeneration;
        _sectionTypeGeneration = typeGeneration;
        _bSectionListBuilt     = SW_TRUE;
        return _listVisibleSection;
    }

    void PreferencesViewModel::collectHiddenProperties( vector<hashed_string>& outListHidden ) const
    {
        outListHidden.clear();
        const bool bShowsModifiedOnly = _bModifiedOnly == SW_TRUE && _pSelected != nullptr && _pSelected->_pfnGetType() != nullptr;
        if ( bShowsModifiedOnly == false )
            return;
        for ( const PropertyInfo& prop : _pSelected->_pfnGetType()->getProperties() )
        {
            if ( EditorPreferencesStore::isPropertyModified( prop, ObjectAddress{ _pSelected->_pInstance }, ObjectAddress{ _pSelected->_pDefault } ) == false )
                outListHidden.push_back( prop._name );
        }
    }

    void PreferencesViewModel::selectSection( const EditorPreferencesRegistration& registration )
    {
        _pSelected = &registration;
        syncHistorySource();
    }

    void PreferencesViewModel::recordEdited( string_view label )
    {
        if ( _pSelected != nullptr && _pSelected->_pfnOnChanged != nullptr )
            _pSelected->_pfnOnChanged( *_pSelected );
        _pHistory->getEditRecorder().notifyEdited( label );
        requestSave();
    }

    void PreferencesViewModel::flushEdit()
    {
        _pHistory->flush();
    }

    CommandStack& PreferencesViewModel::getCommandStack()
    {
        return _pHistory->getStack();
    }

    void PreferencesViewModel::syncHistorySource()
    {
        using PreferencesRegistry = NamedEntryRegistry<EditorPreferencesRegistration>;
        EditSnapshotHistory<string>::Source source;
        if ( _pSelected != nullptr && _pSelected->_pfnGetType() != nullptr ) // 그리기 함수 페이지는 값의 주인이 따로 있다
        {
            // 이름 글은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 두 델리게이트가 공유 상태로 쥔다.
            const shared_ptr<const string> pSectionID = make_shared<const string>( _pSelected->_pID );
            source._capture                           = SW_DELEGATE_LAMBDA( Delegate<string()>, [pSectionID]()
            {
                const EditorPreferencesRegistration* pSection = PreferencesRegistry::find( *pSectionID );
                return pSection != nullptr ? JSONSerializer::serialize( pSection->_pInstance, *pSection->_pfnGetType() ).value_or( string{} ) : string{};
            } );
            source._apply                             = SW_DELEGATE_LAMBDA( Delegate<bool( const string& )>, [this, pSectionID]( const string& text )
            { return restoreSection( *pSectionID, text ); } );
        }
        _pHistory->selectSource( std::move( source ) );
    }

    bool PreferencesViewModel::restoreSection( const string& sectionID, string_view text )
    {
        const EditorPreferencesRegistration* pSection = NamedEntryRegistry<EditorPreferencesRegistration>::find( sectionID );
        // 글은 이 화면이 되돌리기 기록에 써 둔 값이다(`syncHistorySource`). orphan 은 버린다.
        vector<SchemaOrphanValue> listOrphan;
        if ( pSection == nullptr || JSONSerializer::deserialize( pSection->_pInstance, *pSection->_pfnGetType(), text, SerializeReadParams::soft( listOrphan ) )._result == SerializeReadResult::NotParsed )
            return false;
        if ( pSection->_pfnOnChanged != nullptr )
            pSection->_pfnOnChanged( *pSection );
        requestSave();
        return true;
    }

    void PreferencesViewModel::resetSelectedSection()
    {
        if ( _pSelected == nullptr )
            return;
        EditorPreferencesStore::resetSection( *_pSelected );
        _pHistory->getEditRecorder().notifyEdited( "Reset Section" );
        requestSave();
    }

    void PreferencesViewModel::savePendingChanges( bool bForce )
    {
        if ( _pendingSaveTime.has_value() == false )
            return;
        if ( bForce == false && MonotonicClock::now() - *_pendingSaveTime < kSaveDelay )
            return;
        if ( _save() )
        {
            _pendingSaveTime.reset();
            return;
        }
        // 쓰지 못했다(이유는 saveAll 이 경고로 남겼다). 기다림을 지우면 고친 값이 다음 편집까지 파일에 가지 않는다 — 기다린 시간을 다시 재고 그 뒤에 다시 쓴다.
        _pendingSaveTime = MonotonicClock::now();
    }

    void PreferencesViewModel::closeView()
    {
        flushEdit();
        savePendingChanges( true );
    }

    void PreferencesViewModel::requestSave()
    {
        if ( _pendingSaveTime.has_value() == false )
            _pendingSaveTime = MonotonicClock::now();
    }
} // namespace sw::editor
