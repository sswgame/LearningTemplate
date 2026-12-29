#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Asset/Animation/Model/SpriteLibraryEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSpriteLibraryEditModel )

// SpriteLibraryEditModelTest — 스프라이트 라이브러리 편집 모델: 라벨 · 분류 더하기와 빼기, 아틀라스 칸 고르기, 부모(`_base`)에서 물려받은 라벨 덮어쓰기와 되돌리기.
// 명령마다 실행 → 되돌리기 한 단계를 보고, 고친 원문을 런타임(`SpriteLibrary`)으로 다시 읽어 같은 값인지 본다. 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct SpriteLibraryEditModelTestAccess @brief `SpriteLibraryEditModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SpriteLibraryEditModelTestAccess
    {
        static constexpr const utf8* kFindRow = "findRow";
        static constexpr const utf8* kSetLabelRect = "setLabelRect";

        static optional<uint32> findRow( const SpriteLibraryEditModel& self, string_view category, string_view label ) { return test::ReflectedMethod<optional<uint32>( string_view, string_view )>::call( self, kFindRow, category, label ); }
        static bool             setLabelRect( SpriteLibraryEditModel& self, uint32 row, const float4& uvRect ) { return test::ReflectedMethod<bool( uint32, const float4& )>::call( self, kSetLabelRect, row, uvRect ); }
    };

    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    constexpr const utf8* kBodyXML = "<SpriteLibrary _atlasPath=\"engine/textures/test/quadrants.dds\">\n"
                                     "  <_listCategory>\n"
                                     "    <!-- 몸 -->\n"
                                     "    <SpriteLibraryCategory _name=\"Body\">\n"
                                     "      <_listLabel>\n"
                                     "        <SpriteLibraryLabel _name=\"Idle\" _uvRect=\"0,0,0.5,0.5\"/>\n"
                                     "        <SpriteLibraryLabel _name=\"Run\" _uvRect=\"0,0.5,0.5,0.5\"/>\n"
                                     "      </_listLabel>\n"
                                     "    </SpriteLibraryCategory>\n"
                                     "  </_listCategory>\n"
                                     "</SpriteLibrary>\n";

    constexpr float32 kTolerance = 1.0e-5f;

    /** @brief 부모 파일(`kBodyXML`)을 @p domain 에 쓰고, 그것을 물려받기만 하는 변형의 원문을 돌려줍니다. */
    string makeVariantXML( const test::ScopedScratchDomain& domain )
    {
        SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.spritelib.xml" ), string{ kBodyXML } ).has_value() );
        string variant = "<SpriteLibrary _base=\"";
        variant += test::ScopedScratchDomain::makeID( "base.spritelib.xml" ).str();
        variant += "\"/>\n";
        return variant;
    }
} // namespace

// 라벨 · 분류를 더하면 겹치지 않는 이름으로 서고, 빼면 비게 된 분류도 함께 사라진다. 되돌리면 원문이 그대로 돌아온다.
SW_TEST_CASE( SpriteLibraryEditModelTest, AddsAndRemovesLabels )
{
    CommandStack           modelStack{ kTestLimit };
    SpriteLibraryEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kBodyXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getRows().size() );

    const optional<uint32> label = model.addLabel( 1 );
    SW_REQUIRE_TRUE( label.has_value() );
    SW_EXPECT_EQUAL( uint32( 2 ), *label );
    SW_EXPECT_EQUAL( string( "Body" ), model.getCategory( model.getRows()[*label] )._name );
    SW_EXPECT_NEAR( 0.5f, model.getLabel( model.getRows()[*label] )._uvRect._y, kTolerance ); // 고른 라벨의 프레임을 물려받는다
    const optional<uint32> secondLabel = model.addLabel( *label );
    SW_REQUIRE_TRUE( secondLabel.has_value() );
    SW_EXPECT_TRUE( model.getLabel( model.getRows()[*secondLabel] )._name != model.getLabel( model.getRows()[*label] )._name );

    const optional<uint32> category = model.addCategory();
    SW_REQUIRE_TRUE( category.has_value() );
    SpriteLibrary reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "SpriteLibraryEditModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), reloaded._listCategory.size() );
    SW_EXPECT_EQUAL( size_t( 4 ), reloaded._listCategory[0]._listLabel.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), reloaded._listCategory[1]._listLabel.size() );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 몸 -->" ) != string::npos );

    SW_REQUIRE_TRUE( model.removeLabel( *category ) );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getLibrary()._listCategory.size() );
    SW_EXPECT_FALSE( model.addLabel( 99 ).has_value() );

    for ( uint32 step = 0; step < 4; ++step )
    {
        SW_REQUIRE_TRUE( modelStack.undo() );
    }
    SW_EXPECT_EQUAL( string( kBodyXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );
}

// 아틀라스 칸은 열 · 행으로 나눈 비율이 프레임이 된다. 아틀라스 밖과 이미 같은 칸은 단계를 남기지 않는다. 크기를 모르는 아틀라스의 픽셀 테두리는 로더가 거절한다.
SW_TEST_CASE( SpriteLibraryEditModelTest, PickedCellBecomesTheFrame )
{
    CommandStack           modelStack{ kTestLimit };
    SpriteLibraryEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kBodyXML ) );

    SW_REQUIRE_TRUE( model.pickCell( 0, 0.6f, 0.3f, 4, 4 ) );
    const float4 uvRect = model.getLabel( model.getRows()[0] )._uvRect;
    SW_EXPECT_NEAR( 0.5f, uvRect._x, kTolerance );
    SW_EXPECT_NEAR( 0.25f, uvRect._y, kTolerance );
    SW_EXPECT_NEAR( 0.25f, uvRect._z, kTolerance );
    SW_EXPECT_NEAR( 0.25f, uvRect._w, kTolerance );
    SW_EXPECT_FALSE( model.pickCell( 0, 0.6f, 0.3f, 4, 4 ) );
    SW_EXPECT_FALSE( model.pickCell( 0, 1.5f, 0.3f, 4, 4 ) );

    CatalogFieldRow border{};
    border._name = "_borderPixels";
    SW_EXPECT_LOG( "SpriteLibrary.BorderNeedsAtlasSize" ); // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    SW_EXPECT_FALSE( model.commitField( *model.getRows()[0]._element, border, "4,0,0,0" ) );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kBodyXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );
}

// 변형 파일 — 물려받은 라벨의 프레임을 정하면 그 라벨만 이 파일에 적히고 `_base` 는 남는다. 덮어쓴 라벨을 빼면 부모의 값으로 돌아가고, 물려받은 다른 라벨은 사라지지 않는다.
SW_TEST_CASE( SpriteLibraryEditModelTest, VariantWritesOnlyItsOverrides )
{
    const test::ScopedScratchDomain domain;
    const string                    variant = makeVariantXML( domain );

    CommandStack           modelStack{ kTestLimit };
    SpriteLibraryEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( variant ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getRows().size() );
    SW_EXPECT_FALSE( model.getRows()[1]._element.has_value() );
    SW_EXPECT_FALSE( model.findCategoryElement( 1 ).has_value() );

    SW_REQUIRE_TRUE( SpriteLibraryEditModelTestAccess::setLabelRect( model, 1, float4{ 0.5f, 0.0f, 0.5f, 0.5f } ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getRows().size() );
    SW_EXPECT_FALSE( model.getRows()[0]._element.has_value() );
    SW_REQUIRE_TRUE( model.getRows()[1]._element.has_value() );
    SW_EXPECT_TRUE( model.findCategoryElement( 1 ).has_value() );
    SW_EXPECT_NEAR( 0.5f, model.getLabel( model.getRows()[1] )._uvRect._x, kTolerance );
    const string& text = model.getDocument().getText();
    SW_EXPECT_TRUE( text.find( "_base=" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "\"Run\"" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "\"Idle\"" ) == string::npos );
    SW_EXPECT_TRUE( text.find( "_atlasPath" ) == string::npos );

    SW_REQUIRE_TRUE( model.removeLabel( 1 ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getRows().size() );
    SW_EXPECT_FALSE( model.getRows()[1]._element.has_value() );
    SW_EXPECT_NEAR( 0.0f, model.getLabel( model.getRows()[1] )._uvRect._x, kTolerance );

    // 새 라벨의 이름은 부모의 라벨과도 겹치지 않는다
    const optional<uint32> added = model.addLabel( 0 );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_EXPECT_EQUAL( size_t( 3 ), model.getRows().size() );
    SW_EXPECT_TRUE( model.getRows()[*added]._element.has_value() );
}

// 물려받은 라벨을 빼면 뺀 표시만 이 파일에 적히고 부모 파일은 그대로다. 되돌리면 돌아오고, 뺀 이름으로 다시 더하면 보인다.
SW_TEST_CASE( SpriteLibraryEditModelTest, VariantRemovesInheritedLabels )
{
    const test::ScopedScratchDomain domain;
    const string                    variant = makeVariantXML( domain );

    CommandStack           modelStack{ kTestLimit };
    SpriteLibraryEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( variant ) );
    SW_REQUIRE_TRUE( model.removeLabel( 1 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getRows().size() );
    SW_EXPECT_EQUAL( string( "Idle" ), model.getLabel( model.getRows()[0] )._name );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "_op=\"Remove\"" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "\"Idle\"" ) == string::npos );

    SpriteLibrary reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "SpriteLibraryEditModelTest" ) );
    SW_EXPECT_TRUE( reloaded.findLabel( "Body", "Idle" ) != nullptr );
    SW_EXPECT_TRUE( reloaded.findLabel( "Body", "Run" ) == nullptr );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( variant, model.getDocument().getText() );
    SW_EXPECT_EQUAL( size_t( 2 ), model.getRows().size() );
}

// 부모의 분류에서 마지막 라벨을 빼면 분류째 빠진다(빈 분류는 행이 없어 고를 수 없다). 이 파일이 더한 라벨이 마지막이어도 같다.
SW_TEST_CASE( SpriteLibraryEditModelTest, VariantRemovesTheEmptiedCategory )
{
    const test::ScopedScratchDomain domain;
    const string                    variant = makeVariantXML( domain );

    CommandStack           modelStack{ kTestLimit };
    SpriteLibraryEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( variant ) );
    SW_REQUIRE_TRUE( model.removeLabel( 1 ) );
    SW_REQUIRE_TRUE( model.removeLabel( 0 ) );
    SW_EXPECT_TRUE( model.getRows().empty() );
    SW_EXPECT_TRUE( model.getLibrary()._listCategory.empty() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getRows().size() );

    const optional<uint32> added = model.addLabel( 0 );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_REQUIRE_TRUE( model.removeLabel( 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getRows().size() );
    SW_REQUIRE_TRUE( model.removeLabel( 0 ) );
    SW_EXPECT_TRUE( model.getLibrary()._listCategory.empty() );
}

// 뺀 이름으로 다시 더한 라벨 · 분류는 부모의 것이 아니라 새 것이다. 뺀 표시(`_op="Remove"`)가 남으면 더한 것이 보이지 않는다. 그것을 다시 빼도 부모의 것은 돌아오지 않는다.
SW_TEST_CASE( SpriteLibraryEditModelTest, RemovedNameCanBeAddedAgain )
{
    const test::ScopedScratchDomain domain;
    const string                    parentXML = "<SpriteLibrary _atlasPath=\"engine/textures/test/quadrants.dds\"><_listCategory><SpriteLibraryCategory _name=\"Category\"><_listLabel>"
                             "<SpriteLibraryLabel _name=\"Label\" _uvRect=\"0.5,0,0.5,0.5\"/><SpriteLibraryLabel _name=\"Idle\" _uvRect=\"0,0,0.5,0.5\"/>"
                             "</_listLabel></SpriteLibraryCategory></_listCategory></SpriteLibrary>\n";
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.spritelib.xml" ), parentXML ).has_value() );
    string variant = "<SpriteLibrary _base=\"";
    variant += test::ScopedScratchDomain::makeID( "base.spritelib.xml" ).str();
    variant += "\"/>\n";

    CommandStack           modelStack{ kTestLimit };
    SpriteLibraryEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( variant ) );
    const optional<uint32> inherited = SpriteLibraryEditModelTestAccess::findRow( model, "Category", "Label" );
    SW_REQUIRE_TRUE( inherited.has_value() );
    SW_REQUIRE_TRUE( model.removeLabel( *inherited ) );
    const optional<uint32> label = model.addLabel( 0 );
    SW_REQUIRE_TRUE( label.has_value() );
    SW_EXPECT_EQUAL( string( "Label" ), model.getLabel( model.getRows()[*label] )._name );
    SW_EXPECT_NEAR( 0.0f, model.getLabel( model.getRows()[*label] )._uvRect._x, kTolerance );
    SW_REQUIRE_TRUE( model.removeLabel( *label ) );
    SW_EXPECT_FALSE( SpriteLibraryEditModelTestAccess::findRow( model, "Category", "Label" ).has_value() );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getRows().size() );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "_uvRect" ) == string::npos ); // 다시 더할 때 되살아날 칸이 남지 않는다

    SW_REQUIRE_TRUE( model.removeLabel( 0 ) );
    SW_REQUIRE_TRUE( model.getRows().empty() );
    const optional<uint32> category = model.addCategory();
    SW_REQUIRE_TRUE( category.has_value() );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getRows().size() ); // 부모의 Idle 은 돌아오지 않는다
    SW_EXPECT_EQUAL( string( "Category" ), model.getCategory( model.getRows()[*category] )._name );
    SW_REQUIRE_TRUE( model.removeLabel( *category ) );
    SW_EXPECT_TRUE( model.getLibrary()._listCategory.empty() );
}

SW_TEST_FILE_END()
