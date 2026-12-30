#include "pch.h"

#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Config/Preferences/Model/PreferencesViewModel.h"

#include "Engine/System/Module/ModuleCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPreferencesViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /**
     * @brief 값 있는 섹션 하나와 그리기 함수 페이지 하나를 등록부에 잠시 올립니다. 값은 프로퍼티가 둘인 `ModuleOverride`(`_name` · `_bEnabled`)를 빌려 씁니다.
     * @details 항목을 등록자 없이 목록에 바로 올린다 — 등록자의 떼기는 진짜 환경설정 파일에 쓴다(테스트는 그 파일에 쓰지 않는다). 파일 값을 입힌 것으로 두어 파일을 읽지도 않는다.
     *          저장(`savePendingChanges` · `closeView`)은 파일 대신 `_saveCount` 를 세는 함수로 가고, `_bSaveSucceeds` 로 쓰기가 지는 경우를 정한다.
     */
    struct PreferencesViewModelTest
    {
        static inline int32 s_changedCount = 0;

        ModuleOverride                _instance;
        ModuleOverride                _default;
        EditorPreferencesRegistration _section;
        EditorPreferencesRegistration _page;
        EditInteraction               _interaction; ///< 창의 `EditorWidgets::getEditInteraction` 자리 — 테스트가 끌기를 정한다
        uint32                        _saveCount;
        uint8                         _bSaveSucceeds : 1;
        PreferencesViewModel          _model;
        Subscription                 _sectionSubscription; ///< 구독은 줄 다음에 선언한다 — 먼저 풀려 줄이 목록에서 빠진다
        Subscription                  _pageSubscription;

        PreferencesViewModelTest()
            : _instance{
        }
            , _default{}
            , _section{ { "zztest.section", 1000000 }, "ZzTest/Section", &ModuleOverride::StaticType, &_instance, &_default, &PreferencesViewModelTest::onChanged, nullptr, SW_TRUE },
            _page{ { "zztest.page", 1000001 }, "ZzTest/Page", &EditorPreferencesPageNone::getType, nullptr, nullptr, nullptr, &PreferencesViewModelTest::drawPage, SW_TRUE },
            _interaction{ EditInteraction::Commit },
            _saveCount{ 0 },
            _bSaveSucceeds{ SW_TRUE },
            _model{ SW_DELEGATE_LAMBDA( Delegate<EditInteraction()>, [this]()
        { return _interaction; } ),
                    SW_DELEGATE_LAMBDA( PreferencesViewModel::SaveDelegate, [this]()
        {
            ++_saveCount;
            return _bSaveSucceeds == SW_TRUE;
        } ) },
            _sectionSubscription{},
            _pageSubscription{}
        {
            s_changedCount       = 0;
            _sectionSubscription = NamedEntryRegistry<EditorPreferencesRegistration>::subscribeEntry( &_section );
            _pageSubscription    = NamedEntryRegistry<EditorPreferencesRegistration>::subscribeEntry( &_page );
            SW_EXPECT_TRUE( _sectionSubscription.isActive() );
            SW_EXPECT_TRUE( _pageSubscription.isActive() );
        }

        static void onChanged( const EditorPreferencesRegistration& /*registration*/ ) { ++s_changedCount; }
        static void drawPage() {}

        static bool contains( const vector<const EditorPreferencesRegistration*>& listSection, const EditorPreferencesRegistration& section )
        {
            for ( const EditorPreferencesRegistration* pSection : listSection )
            {
                if ( pSection == &section )
                    return true;
            }
            return false;
        }
    };
} // namespace

SW_TEST_CASE_F( PreferencesViewModelTest, EmptyFilterShowsEverySectionAndSelectsOne )
{
    const vector<const EditorPreferencesRegistration*>& listVisible = _model.refreshVisibleSections( "" );

    SW_EXPECT_EQUAL( NamedEntryRegistry<EditorPreferencesRegistration>::getCount(), _model.getVisibleSectionCount() );
    SW_EXPECT_TRUE( contains( listVisible, _section ) );
    SW_EXPECT_TRUE( contains( listVisible, _page ) );
    SW_EXPECT_TRUE( _model.findSelected() == listVisible.front() );
}

SW_TEST_CASE_F( PreferencesViewModelTest, FilterMatchesLabelCaseInsensitively )
{
    const vector<const EditorPreferencesRegistration*>& listVisible = _model.refreshVisibleSections( "zztest/section" );

    SW_REQUIRE_EQUAL( 1u, _model.getVisibleSectionCount() );
    SW_EXPECT_TRUE( listVisible.front() == &_section );
    SW_EXPECT_TRUE( _model.findSelected() == &_section );
}

SW_TEST_CASE_F( PreferencesViewModelTest, FilterMatchesPropertyNameOfValueSectionOnly )
{
    const vector<const EditorPreferencesRegistration*>& listVisible = _model.refreshVisibleSections( "_bEnabled" );

    SW_EXPECT_TRUE( contains( listVisible, _section ) );
    SW_EXPECT_FALSE( contains( listVisible, _page ) ); // 그리기 함수 쪽은 이름으로만 찾는다
}

SW_TEST_CASE_F( PreferencesViewModelTest, NoMatchSelectsNothing )
{
    (void)_model.refreshVisibleSections( "" );
    SW_EXPECT_NOT_NULL( _model.findSelected() );

    (void)_model.refreshVisibleSections( "no section is named this" );

    SW_EXPECT_EQUAL( 0u, _model.getVisibleSectionCount() );
    SW_EXPECT_NULL( _model.findSelected() );
}

SW_TEST_CASE_F( PreferencesViewModelTest, SelectionStaysWhileVisibleAndMovesWhenFilteredOut )
{
    (void)_model.refreshVisibleSections( "zztest" );
    _model.selectSection( _page );
    (void)_model.refreshVisibleSections( "ZZTEST/" );
    SW_EXPECT_TRUE( _model.findSelected() == &_page );

    (void)_model.refreshVisibleSections( "zztest/section" );
    SW_EXPECT_TRUE( _model.findSelected() == &_section );
}

SW_TEST_CASE_F( PreferencesViewModelTest, SectionRemovedByModuleUnloadIsNotHeld )
{
    (void)_model.refreshVisibleSections( "zztest/section" );
    SW_EXPECT_TRUE( _model.findSelected() == &_section );

    _sectionSubscription.reset();
    (void)_model.refreshVisibleSections( "zztest/section" ); // 검색 글은 같고 등록 세대만 바뀌었다

    SW_EXPECT_NULL( _model.findSelected() );
    SW_EXPECT_EQUAL( 0u, _model.getVisibleSectionCount() );
}

SW_TEST_CASE_F( PreferencesViewModelTest, ModifiedOnlyHidesPropertiesAtDefault )
{
    vector<hashed_string> listHidden;
    _model.selectSection( _section );

    _model.collectHiddenProperties( listHidden );
    SW_EXPECT_TRUE( listHidden.empty() ); // 체크칸을 켜지 않았다

    _model.editModifiedOnly() = SW_TRUE;
_model.collectHiddenProperties( listHidden );
    SW_EXPECT_EQUAL( size_t{ 2 }, listHidden.size() );

    _instance._name = "changed";
    _model.collectHiddenProperties( listHidden );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listHidden.size() );
    SW_EXPECT_TRUE( listHidden[0] == hashed_string( "_bEnabled" ) );
}

SW_TEST_CASE_F( PreferencesViewModelTest, ModifiedOnlyHidesNothingOnAPageOrWithoutSelection )
{
    vector<hashed_string> listHidden;
    _model.editModifiedOnly() = SW_TRUE;

    _model.collectHiddenProperties( listHidden );
    SW_EXPECT_TRUE( listHidden.empty() );

    _model.selectSection( _page );
    _model.collectHiddenProperties( listHidden );
    SW_EXPECT_TRUE( listHidden.empty() );
}

SW_TEST_CASE_F( PreferencesViewModelTest, EditCallsTheCallbackAndWaitsBeforeSaving )
{
    _model.savePendingChanges( true ); // 기다리는 것이 없으면 쓰지 않는다
    SW_EXPECT_EQUAL( 0u, _saveCount );

    _model.selectSection( _section );
    _model.recordEdited( "Edit" );
    SW_EXPECT_EQUAL( 1, s_changedCount );

    _model.savePendingChanges( false ); // 시간이 지나지 않았다 — 끌기 한 번을 한 번의 쓰기로 묶는다
    SW_EXPECT_EQUAL( 0u, _saveCount );
    _model.savePendingChanges( true );
    SW_EXPECT_EQUAL( 1u, _saveCount );
}

// 닫힌 창은 그리지 않아 지연 저장이 돌지 않는다. 닫는 순간 쥔 편집을 한 단계로 올리고 바로 쓴다.
SW_TEST_CASE_F( PreferencesViewModelTest, ClosingTheViewSavesThePendingEdit )
{
    _model.selectSection( _section );
    _interaction    = EditInteraction::Continuous; // 끄다가 놓은 프레임에 닫았다
    _instance._name = "closing";
    _model.recordEdited( "Edit _name" );
    SW_REQUIRE_EQUAL( 0u, _saveCount );
    _interaction = EditInteraction::Commit;

    _model.closeView();
    SW_EXPECT_EQUAL( 1u, _saveCount );
    SW_EXPECT_EQUAL( size_t{ 1 }, _model.getCommandStack().getCommandCount() );
}

// 쓰기가 지면 기다림을 남긴다 — 지우면 고친 값이 다음 편집까지 파일에 가지 않았다. 다음 쓰기가 되면 기다림이 빈다.
SW_TEST_CASE_F( PreferencesViewModelTest, FailedSaveKeepsThePendingSave )
{
    _bSaveSucceeds = SW_FALSE;
    _model.selectSection( _section );
    _model.recordEdited( "Edit" );

    _model.savePendingChanges( true );
    SW_EXPECT_EQUAL( 1u, _saveCount );

    _bSaveSucceeds = SW_TRUE;
    _model.savePendingChanges( true ); // 진 쓰기의 기다림이 남아 다시 쓴다
    SW_EXPECT_EQUAL( 2u, _saveCount );
    _model.savePendingChanges( true );
    SW_EXPECT_EQUAL( 2u, _saveCount );
}

SW_TEST_CASE_F( PreferencesViewModelTest, EditWithoutCallbackStillWaitsToSave )
{
    _model.selectSection( _page );
    _model.recordEdited( "Edit" );
    SW_EXPECT_EQUAL( 0, s_changedCount );
    _model.savePendingChanges( true );
    SW_EXPECT_EQUAL( 1u, _saveCount );
}

SW_TEST_CASE_F( PreferencesViewModelTest, ResetRestoresDefaultsAndCallsTheCallbackOnce )
{
    _instance._name     = "changed";
    _instance._bEnabled = false;
    _model.selectSection( _section );

    _model.resetSelectedSection();

    SW_EXPECT_TRUE( _instance._name == _default._name );
    SW_EXPECT_TRUE( _instance._bEnabled == _default._bEnabled );
    SW_EXPECT_EQUAL( 1, s_changedCount );
    _model.savePendingChanges( true );
    SW_EXPECT_EQUAL( 1u, _saveCount );
}

// 저장 단추가 없는 창이라 잘못 누른 되돌리기 · 편집을 되돌릴 길이 Ctrl+Z 뿐이다 — 끌기는 한 단계, 섹션 되돌리기도 한 단계다.
SW_TEST_CASE_F( PreferencesViewModelTest, EditsAndResetUndoAsOneStepEach )
{
    _model.selectSection( _section );
    _interaction    = EditInteraction::Continuous; // 그리드 칸을 끄는 중이다
    _instance._name = "dragging";
    _model.recordEdited( "Edit _name" );
    _instance._name = "changed";
    _model.recordEdited( "Edit _name" );
    _model.flushEdit();
    SW_EXPECT_FALSE( _model.getCommandStack().undo() ); // 끄는 동안은 거절한다
    _interaction = EditInteraction::Commit;             // 놓았다
    _model.flushEdit();
    SW_EXPECT_EQUAL( size_t{ 1 }, _model.getCommandStack().getCommandCount() );

    _model.resetSelectedSection();
    SW_EXPECT_EQUAL( size_t{ 2 }, _model.getCommandStack().getCommandCount() );
    SW_EXPECT_TRUE( _instance._name == _default._name );

    SW_EXPECT_TRUE( _model.getCommandStack().undo() );
    SW_EXPECT_TRUE( _instance._name == "changed" );
    SW_EXPECT_TRUE( _model.getCommandStack().undo() );
    SW_EXPECT_TRUE( _instance._name == _default._name );
    SW_EXPECT_TRUE( _model.getCommandStack().redo() );
    SW_EXPECT_TRUE( _instance._name == "changed" );
}

SW_TEST_CASE_F( PreferencesViewModelTest, ResetWithoutSelectionDoesNothing )
{
    _model.resetSelectedSection();
    SW_EXPECT_EQUAL( 0, s_changedCount );
    _model.savePendingChanges( true );
    SW_EXPECT_EQUAL( 0u, _saveCount );
}

SW_TEST_FILE_END()
