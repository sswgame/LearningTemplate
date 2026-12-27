// MaterialPreviewInputsTest — 머티리얼 미리보기 입력은 표준 칸(`MaterialStandardProperty`)만 읽고 비슷한 이름으로 짐작하지 않는다.
#include "pch.h"

#include "Editor/Panels/Asset/Material/Model/MaterialPreviewInputs.h"

#include "Engine/Rendering/Graphics/Material/MaterialDef.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMaterialPreviewInputs )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct MaterialPreviewInputsTestUtil
    {
        static MaterialProperty makeProperty( string_view name, MaterialPropertyKind type, string_view value )
        {
            MaterialProperty property;
            property._name  = string( name );
            property._type  = type;
            property._value = string( value );
            return property;
        }
    };
} // namespace

/**
 * @brief [MaterialPreviewInputsTest] 기본색은 표준 칸 Color 다음 BaseColor 이고, 비슷한 이름(`_albedo` · `_emission` · `_metalness`)은 읽지 않는다
 * @details 음성 대조: 이름 짐작 목록을 쓰던 판에서는 `_emission` 이 발광으로, `_metalness` 가 금속도로 읽혔다.
 */
SW_TEST_CASE( MaterialPreviewInputsTest, ReadsStandardPropertiesOnly )
{
    using Util                            = MaterialPreviewInputsTestUtil;
    const vector<MaterialProperty> list   = { Util::makeProperty( "_albedo", MaterialPropertyKind::Color, "1 0 0 1" ), Util::makeProperty( "_baseColor", MaterialPropertyKind::Color, "0 1 0 1" ),
                                              Util::makeProperty( "_emission", MaterialPropertyKind::Color, "1 1 1 1" ), Util::makeProperty( "_metalness", MaterialPropertyKind::Range, "1" ),
                                              Util::makeProperty( "_roughness", MaterialPropertyKind::Range, "0.25" ) };
    const MaterialPreviewInputs    inputs = MaterialPreviewInputs::makeFromProperties( list );
    SW_EXPECT_NEAR( 0.0f, inputs._baseColor._x, 1e-6f ); // BaseColor 칸(초록)이다 — 앞의 `_albedo`(빨강)가 아니다
    SW_EXPECT_NEAR( 1.0f, inputs._baseColor._y, 1e-6f );
    SW_EXPECT_NEAR( 0.0f, inputs._emissive._x, 1e-6f ); // `_emission` 은 발광 칸이 아니다
    SW_EXPECT_NEAR( 0.0f, inputs._metallic, 1e-6f );    // `_metalness` 는 금속도 칸이 아니다
    SW_EXPECT_NEAR( 0.25f, inputs._roughness, 1e-6f );

    // 표준 기본색 칸이 없으면 선언 형식이 색인 첫 칸이다.
    const MaterialPreviewInputs fallback = MaterialPreviewInputs::makeFromProperties( { Util::makeProperty( "_albedo", MaterialPropertyKind::Color, "1 0 0 1" ) } );
    SW_EXPECT_NEAR( 1.0f, fallback._baseColor._x, 1e-6f );
    SW_EXPECT_NEAR( 0.0f, fallback._baseColor._y, 1e-6f );
}

SW_TEST_FILE_END()
