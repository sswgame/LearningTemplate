// CharacterCatalogEditModelTest — 캐릭터 카탈로그 편집 모델: 물려받은 칸과 적은 칸의 구분, 씨앗 미리 보기, 덮어쓰기 · 복제 · 빼기와 되돌리기(nogpu).
// 고친 원문을 런타임 로더(`CharacterCatalog`)로 다시 읽어 같은 값인지 본다(데이터 왕복).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Character/Model/CharacterCatalogEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestCharacterCatalogEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도
    constexpr float32         kTolerance = MathUtil::kLooseEpsilon;
    constexpr float32         kMinScale  = 0.9f;
    constexpr float32         kMaxScale  = 1.2f;
    constexpr uint32          kGuard     = 0;
    constexpr uint32          kChild     = 1; ///< `guard` 를 물려받고 아무것도 적지 않는다(`captain`)

    /** @brief 몸 프리팹을 임시 도메인에 쓰고, 그것을 가리키는 카탈로그 글(틀 · 그 자식 · 손자)을 짓습니다. */
    struct CharacterEditFixture
    {
        static constexpr const utf8* kBodyFile = "catalogbody.prefab.xml";

        CharacterEditFixture()
        {
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( kBodyFile ),
                                                  R"(<Prefab formatVersion="0" name="Body"><GameObject _schemaVersion="0" _name="Body" _bActive="true"><_listComponent>)"
                                                  R"(<CharacterControllerComponent _localID="7101" _radius="0.3" _halfHeight="0.5"/>)"
                                                  R"(<CharacterEquipmentComponent _localID="7103"/>)"
                                                  R"(</_listComponent></GameObject></Prefab>)" )
                                 .has_value() );
            const string                              bodyID = test::ScopedScratchDomain::makeID( kBodyFile ).str();
            StringBuilder<constant::buffer::kMax1024> text;
            text.appendFormat( "<CharacterCatalog>\n"
                               "  <!-- 마을 -->\n"
                               "  <Character id=\"villager\" _abstract=\"true\" body=\"%#\"><Scale min=\"0.9\" max=\"1.2\"/></Character>\n"
                               "  <Character id=\"guard\" _base=\"villager\"><Equipment slot=\"Head\" item=\"helm\"/></Character>\n"
                               "  <Character id=\"captain\" _base=\"guard\"/>\n"
                               "</CharacterCatalog>\n",
                               bodyID.c_str() );
            _text = string( text.view() );
        }

        const string& getText() const { return _text; }

    private:
        test::ScopedScratchDomain _domain{};
        string                    _text{};
    };
} // namespace

// 틀은 행이 없고, 이 항목이 적은 줄만 원소 번호를 가진다. 값은 상속을 펼친 것이고 미리 보기는 그 범위 안이다.
SW_TEST_CASE( CharacterCatalogEditModelTest, RowsTellWrittenFromInherited )
{
    const CharacterEditFixture fixture;
    CommandStack               modelStack{ kTestLimit };
    CharacterCatalogEditModel  model{ modelStack };
    SW_REQUIRE_TRUE( model.load( fixture.getText() ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getCharacterRows().size() );

    const CharacterCatalogEditModel::Row& guard = model.getCharacterRows()[kGuard];
    SW_EXPECT_EQUAL( string( "villager" ), guard._base );
    SW_EXPECT_FALSE( guard._scaleElement.has_value() );
    SW_REQUIRE_EQUAL( size_t( 1 ), guard._listEquipmentElement.size() );
    SW_EXPECT_TRUE( guard._listEquipmentElement[0].has_value() );

    const CharacterCatalogEditModel::Row& child = model.getCharacterRows()[kChild];
    SW_REQUIRE_EQUAL( size_t( 1 ), child._listEquipmentElement.size() );
    SW_EXPECT_FALSE( child._listEquipmentElement[0].has_value() );
    const CharacterDef* const pChild = model.findDef( kChild );
    SW_REQUIRE_NOT_NULL( pChild );
    SW_EXPECT_NEAR( kMaxScale, pChild->_scale._max, kTolerance );

    SW_REQUIRE_TRUE( child._previewScale.has_value() );
    const float32 scale = *child._previewScale;
    SW_EXPECT_TRUE( kMinScale <= scale && scale <= kMaxScale );
    SW_EXPECT_EQUAL( size_t( 1 ), child._listPreviewEquipment.size() );

    const uint32 seed = model.getPreviewSeed();
    model.reroll();
    SW_EXPECT_TRUE( model.getPreviewSeed() != seed );
    SW_REQUIRE_TRUE( model.getCharacterRows()[kChild]._previewScale.has_value() );
    SW_EXPECT_TRUE( *model.getCharacterRows()[kChild]._previewScale != scale );
    SW_EXPECT_EQUAL( fixture.getText(), model.getDocument().getText() ); // 미리 보기는 문서를 바꾸지 않는다
}

// 덮어쓰기는 지금 값을 그 항목에 적고 되돌리기 한 단계씩이다.
SW_TEST_CASE( CharacterCatalogEditModelTest, OverridesWriteIntoTheEntry )
{
    const CharacterEditFixture fixture;
    CommandStack               modelStack{ kTestLimit };
    CharacterCatalogEditModel  model{ modelStack };
    SW_REQUIRE_TRUE( model.load( fixture.getText() ) );

    SW_REQUIRE_TRUE( model.overrideScale( kChild ) );
    SW_REQUIRE_TRUE( model.overrideEquipment( kChild, 0 ) );
    const CharacterCatalogEditModel::Row& child = model.getCharacterRows()[kChild];
    SW_EXPECT_TRUE( child._scaleElement.has_value() );
    SW_EXPECT_TRUE( child._listEquipmentElement[0].has_value() );
    SW_EXPECT_FALSE( model.overrideScale( kChild ) ); // 이미 적었다
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 마을 -->" ) != string::npos );

    CharacterCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "CharacterCatalogEditModelTest" ) );
    const CharacterDef* const pChild = reloaded.find( hashed_string( "captain" ) );
    SW_REQUIRE_NOT_NULL( pChild );
    SW_EXPECT_NEAR( kMinScale, pChild->_scale._min, kTolerance );
    SW_REQUIRE_EQUAL( size_t( 1 ), pChild->_listEquipment.size() );
    SW_EXPECT_EQUAL( string( "helm" ), string( pChild->_listEquipment[0]._item.c_str() ) );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( fixture.getText(), model.getDocument().getText() );
}

// 복제는 겹치지 않는 id 로 바로 뒤에 놓이고, 빼면 그 행만 사라진다.
SW_TEST_CASE( CharacterCatalogEditModelTest, DuplicateAndRemoveCharacters )
{
    const CharacterEditFixture fixture;
    CommandStack               modelStack{ kTestLimit };
    CharacterCatalogEditModel  model{ modelStack };
    SW_REQUIRE_TRUE( model.load( fixture.getText() ) );

    SW_REQUIRE_TRUE( model.addCharacter( kGuard ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getCharacterRows().size() );
    SW_EXPECT_EQUAL( hashed_string( "guard_copy" ), model.getCharacterRows()[kGuard + 1]._id );
    SW_REQUIRE_TRUE( model.removeCharacter( kGuard + 1 ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getCharacterRows().size() );
    SW_EXPECT_EQUAL( hashed_string( "captain" ), model.getCharacterRows()[kChild]._id );
    SW_EXPECT_FALSE( model.addCharacter( 9 ) );
    SW_EXPECT_FALSE( model.removeCharacter( 9 ) );
}

SW_TEST_FILE_END()
