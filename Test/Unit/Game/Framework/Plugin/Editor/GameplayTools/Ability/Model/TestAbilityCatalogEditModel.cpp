#include "pch.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Ability/Model/AbilityCatalogEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAbilityCatalogEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct AbilityCatalogEditModelTestAccess @brief `AbilityCatalogEditModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AbilityCatalogEditModelTestAccess
    {
        static constexpr const utf8* kFindEntry = "findEntry";

        static optional<int32> findEntry( const AbilityCatalogEditModel& self, AbilityEntryType type, string_view id ) { return test::ReflectedMethod<optional<int32>( AbilityEntryType, string_view )>::call( self, kFindEntry, type, id ); }
    };

    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 이펙트 셋 · 어빌리티 둘 · 세트 하나 · 큐 연출 하나. 세트는 없는 어빌리티 GA_Missing 을 가리킨다. */
    constexpr const utf8* kCatalogXML = "<AbilityCatalog>\n"
                                        "  <!-- 피해 -->\n"
                                        "  <AbilityEffect id=\"GE_Damage\" durationPolicy=\"Instant\">\n"
                                        "    <Cue tag=\"AbilityCue.Hit.Fire\"/>\n"
                                        "  </AbilityEffect>\n"
                                        "  <AbilityEffect id=\"GE_Cost\" durationPolicy=\"Instant\"/>\n"
                                        "  <AbilityEffect id=\"GE_Cooldown\" durationPolicy=\"HasDuration\" duration=\"1\"/>\n"
                                        "  <Ability id=\"GA_Bolt\" class=\"Projectile\" cost=\"GE_Cost\" cooldown=\"GE_Cooldown\">\n"
                                        "    <Param name=\"damageEffect\" text=\"GE_Damage\"/>\n"
                                        "    <Param name=\"projectile\" text=\"arena_bolt\"/>\n"
                                        "  </Ability>\n"
                                        "  <Ability id=\"GA_Free\" class=\"Projectile\" cost=\"\"/>\n"
                                        "  <AbilitySet id=\"Player\">\n"
                                        "    <Ability id=\"GA_Bolt\" input=\"1\"/>\n"
                                        "    <Ability id=\"GA_Missing\" input=\"2\"/>\n"
                                        "  </AbilitySet>\n"
                                        "  <AbilityCue tag=\"AbilityCue.Hit\"><Item type=\"Sound\" event=\"Hit\"/></AbilityCue>\n"
                                        "</AbilityCatalog>\n";

    struct AbilityCatalogEditModelTestUtil
    {
        static optional<int32> findReference( const AbilityCatalogEditModel& model, string_view label, string_view targetID )
        {
            const vector<AbilityCatalogEditModel::Reference>& listReference = model.getReferences();
            for ( int32 index = 0; index < static_cast<int32>( listReference.size() ); ++index )
            {
                const AbilityCatalogEditModel::Reference& reference = listReference[static_cast<size_t>( index )];
                if ( string_view( reference._label ) == label && string_view( reference._targetID ) == targetID )
                    return index;
            }
            return nullopt;
        }
    };
    using Util = AbilityCatalogEditModelTestUtil;
} // namespace

// 항목과 참조는 로더의 뜻을 따른다 — 비용 · 쿨다운 · 세트 구성은 필수, 이펙트 이름의 Param 은 연결만, 큐는 가장 가까운 조상 태그의 연출, 빈 cost 는 참조가 아니다.
SW_TEST_CASE( AbilityCatalogEditModelTest, ReferencesFollowTheLoader )
{
    // 큐는 태그 표의 부모 사슬을 오른다(런타임 `AbilityCatalog::findCue` 와 같다) - 단위 실행은 팩 tags.xml 을 읽지 않아 쓰는 태그를 선언한다.
    (void)test::TestRunner::declareTestTag( "AbilityCue.Hit.Fire" );
    CommandStack            modelStack{ kTestLimit };
    AbilityCatalogEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kCatalogXML ) );
    SW_REQUIRE_EQUAL( 7u, static_cast<uint32>( model.getEntries().size() ) );
    const int32 bolt = AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::Ability, "GA_Bolt" ).value();

    vector<int32> listFrom;
    model.collectReferencesFrom( bolt, listFrom );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( listFrom.size() ) ); // cost · cooldown · param damageEffect(arena_bolt 는 이펙트가 아니다)
    const optional<int32> param = Util::findReference( model, "param damageEffect", "GE_Damage" );
    SW_REQUIRE_TRUE( param.has_value() );
    SW_EXPECT_TRUE( model.getReferences()[static_cast<size_t>( *param )]._bRequired == SW_FALSE );

    // GA_Free 의 cost="" 는 "없음" 을 적은 것이다.
    model.collectReferencesFrom( AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::Ability, "GA_Free" ).value(), listFrom );
    SW_EXPECT_TRUE( listFrom.empty() );

    const optional<int32> cue = Util::findReference( model, "cue", "AbilityCue.Hit.Fire" );
    SW_REQUIRE_TRUE( cue.has_value() );
    SW_EXPECT_TRUE( model.getReferences()[static_cast<size_t>( *cue )]._target == AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::Presentation, "AbilityCue.Hit" ) );

    // 쓰이는 곳: GE_Cost 는 GA_Bolt 하나가 쓴다.
    vector<int32> listTo;
    model.collectReferencesTo( AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::Effect, "GE_Cost" ).value(), listTo );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listTo.size() ) );
    SW_EXPECT_EQUAL( bolt, model.getReferences()[static_cast<size_t>( listTo[0] )]._from );
}

// 큐가 다른 큐를 부르는 항목은 필수 참조다 — 로더가 없는 큐를 거절한다. 다른 종류의 항목은 참조가 아니다.
SW_TEST_CASE( AbilityCatalogEditModelTest, CueItemsReferenceOtherCues )
{
    (void)test::TestRunner::declareTestTag( "AbilityCue.Hit.Fire" );
    (void)test::TestRunner::declareTestTag( "AbilityCue.Heal" );
    CommandStack            modelStack{ kTestLimit };
    AbilityCatalogEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( "<AbilityCatalog>\n"
                                 "  <AbilityCue tag=\"AbilityCue.Heal\"><Item type=\"Sound\" event=\"Heal\"/><Item type=\"Cue\" tag=\"AbilityCue.Hit.Fire\"/></AbilityCue>\n"
                                 "  <AbilityCue tag=\"AbilityCue.Hit\"><Item type=\"Cue\" tag=\"AbilityCue.Missing\"/></AbilityCue>\n"
                                 "</AbilityCatalog>\n" ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( model.getReferences().size() ) );
    const optional<int32> linked = Util::findReference( model, "cue", "AbilityCue.Hit.Fire" );
    SW_REQUIRE_TRUE( linked.has_value() );
    const AbilityCatalogEditModel::Reference& reference = model.getReferences()[static_cast<size_t>( *linked )];
    const optional<int32>                     hit       = AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::Presentation, "AbilityCue.Hit" );
    SW_REQUIRE_TRUE( hit.has_value() );
    SW_EXPECT_TRUE( reference._bRequired == SW_TRUE );
    SW_EXPECT_TRUE( reference._target == hit );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( model.getIssues().size() ) );
    SW_EXPECT_EQUAL( *hit, model.getIssues()[0]._entry );
    SW_EXPECT_FALSE( model.removeEntry( *hit ) ); // 부르는 큐가 남아 있다
}

// 풀리지 않은 필수 참조는 그 항목의 문제로 보이고, 참조를 바꾸면 사라진다. 원문의 주석은 남는다.
SW_TEST_CASE( AbilityCatalogEditModelTest, UnresolvedReferenceIsAnIssueUntilFixed )
{
    CommandStack            modelStack{ kTestLimit };
    AbilityCatalogEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kCatalogXML ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( model.getIssues().size() ) );
    SW_EXPECT_TRUE( AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::AbilitySet, "Player" ) == model.getIssues()[0]._entry );

    const optional<int32> missing = Util::findReference( model, "set ability", "GA_Missing" );
    SW_REQUIRE_TRUE( missing.has_value() );
    SW_REQUIRE_TRUE( model.setReference( *missing, "GA_Free" ) );
    SW_EXPECT_TRUE( model.getIssues().empty() );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 피해 -->" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "id=\"GA_Free\" input=\"2\"" ) != string::npos );
    // 되돌리기 한 번이면 원래 글이다. Ctrl+Z 와 같이 스택을 직접 되돌려도 항목 표가 따라온다(문서의 적용 콜백).
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( model.getIssues().size() ) );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_TRUE( model.getIssues().empty() );
}

// 다른 항목이 쓰는 항목은 지우지 않는다(지우면 그쪽이 로드에서 풀리지 않는다). 새 항목은 겹치지 않는 id 이고, 세트에 어빌리티를 더할 수 있다.
SW_TEST_CASE( AbilityCatalogEditModelTest, UsedEntriesStayAndNewEntriesAreUnique )
{
    CommandStack            modelStack{ kTestLimit };
    AbilityCatalogEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kCatalogXML ) );
    SW_EXPECT_FALSE( model.removeEntry( AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::Effect, "GE_Cost" ).value() ) );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );
    // 거절 이유는 세션의 상태 줄로 옮겨져 한 번만 보고된다. 넣은 편집은 상태 줄을 비운다.
    model.editSession().reportEdit( false );
    SW_EXPECT_FALSE( model.getSession().getStatus().empty() );
    SW_EXPECT_TRUE( model.getDocument().getError().empty() );

    const int32 added = model.addEntry( AbilityEntryType::Effect ).value();
    model.editSession().reportEdit( true );
    SW_EXPECT_TRUE( model.getSession().getStatus().empty() );
    SW_EXPECT_TRUE( model.getEntries()[static_cast<size_t>( added )]._type == AbilityEntryType::Effect );
    SW_EXPECT_FALSE( AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::Effect, "" ).has_value() );
    SW_EXPECT_TRUE( model.removeEntry( added ) );

    const int32 player = AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::AbilitySet, "Player" ).value();
    SW_REQUIRE_TRUE( model.addSetMember( player, AbilityEntryType::Ability, "GA_Free" ) );
    vector<int32> listFrom;
    model.collectReferencesFrom( AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::AbilitySet, "Player" ).value(), listFrom );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( listFrom.size() ) );
}

// 같은 종류의 id 가 둘이면 찾기는 처음 것이고 둘째만 문제다.
SW_TEST_CASE( AbilityCatalogEditModelTest, DuplicateIDResolvesToTheFirstEntry )
{
    CommandStack            modelStack{ kTestLimit };
    AbilityCatalogEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( "<AbilityCatalog>\n"
                                 "  <AbilityEffect id=\"GE_Twice\"/>\n"
                                 "  <AbilityEffect id=\"GE_Twice\"/>\n"
                                 "</AbilityCatalog>\n" ) );
    SW_EXPECT_EQUAL( 0, AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::Effect, "GE_Twice" ).value() );
    SW_EXPECT_FALSE( AbilityCatalogEditModelTestAccess::findEntry( model, AbilityEntryType::Ability, "GE_Twice" ).has_value() );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( model.getIssues().size() ) );
    SW_EXPECT_EQUAL( 1, model.getIssues()[0]._entry );
}

SW_TEST_FILE_END()
