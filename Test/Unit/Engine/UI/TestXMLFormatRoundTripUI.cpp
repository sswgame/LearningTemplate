// XMLFormatRoundTripUITest — 런타임 UI 의 XML 형식 견본 왕복(nogpu). 전용 서버는 `Engine/UI` 를 짓지 않으므로 견본도 이 폴더에 둔다(서버 구성에서 함께 빠진다).
#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h"

SW_TEST_FILE_BEGIN( TestXMLFormatRoundTripUI )

namespace
{
    const sw::FormatSample kArrUIFormatSample[] = {
        { "sw::UIDocumentElementDef", R"(<Text class="title" width="10">Hello world</Text>)" },
        { "sw::UIStyleVariableDef", R"(<Variable _name="gap" _value="4"/>)" },
        { "sw::UIStyleTypeVariationDef", R"(<TypeVariation _name="Big" _extends="Button"/>)" },
        { "sw::UIStyleRuleDef", R"(<Rule _selector="Button" color="red" width="10"/>)" },
        { "sw::UIStyleNestedDef", R"(<Hover color="blue"/>)" },
    };
} // namespace

/**
 * @brief [XMLFormatRoundTripUITest] 견본을 읽어 쓴 원소는 견본과 꼴이 같고, 그 글을 다시 읽어 쓰면 값까지 같다
 */
SW_TEST_CASE_EACH( XMLFormatRoundTripUITest, SampleSurvivesRewrite, kArrUIFormatSample )
{
    sw::FormatRoundTripTestUtil::expectXMLSurvivesRewrite( param._pTypeName, param._pXML );
}

SW_TEST_FILE_END()
