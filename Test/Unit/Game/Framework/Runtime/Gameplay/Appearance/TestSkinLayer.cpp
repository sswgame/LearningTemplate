// SkinLayerTest — 피부 층(화장 · 문신): 섞기 식과 순서, 배치 변환(이동 · 회전 · 크기 · 대칭), 영역 경계, 번짐(나르기 · 묽힘 · 저항 · 씻기),
// 공유 코드 판 3 왕복(층 · 플레이어 숨김)과 판 1 코드 읽기(nogpu).
#include "pch.h"

#include "Core/Encoding/Base64Util.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/SkinLayerCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelectionTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"

SW_TEST_FILE_BEGIN( TestSkinLayer )

using namespace sw;

namespace
{
    /** @struct SkinSurfaceSampleTestAccess @brief `SkinSurfaceSample` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SkinSurfaceSampleTestAccess
    {
        static constexpr const utf8* kBlend = "blend";

        static float3 blend( const float3& below, const float3& layer, float32 coverage, SkinLayerBlend mode ) { return test::ReflectedMethod<float3( const float3&, const float3&, float32, SkinLayerBlend )>::callStatic<SkinSurfaceSample>( kBlend, below, layer, coverage, mode ); }
    };

    struct SkinLayerSelectionTest
    {
        ItemCatalog        _noItems; ///< 데이터베이스가 빌려 든다 — 먼저 선언해 나중에 사라진다
        AppearanceDatabase _database;

        SkinLayerSelectionTest()
            : _noItems{}
            , _database{}
        {
            load( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)" );
            load( R"(<ItemVisualCatalog><ItemVisual id="body"><Part name="Body" type="Skinned" mesh="body.mesh" material="body.material"/></ItemVisual>
                <ItemVisual id="helm"><Part name="Shell" type="SocketPrefab" prefab="helm.prefab" socket="Head"/></ItemVisual></ItemVisualCatalog>)" );
            load( R"(<CustomizationSchemaCatalog><Palette id="Lips"><Swatch name="Red" color="0.8 0.05 0.1 1"/><Swatch name="Nude" color="0.7 0.45 0.4 1"/></Palette></CustomizationSchemaCatalog>)" );
            load( R"(<SkinLayerCatalog>
                <SkinLayer id="lipstick" category="Makeup" mask="lips.dds" palette="Lips" roughness="0.15" roughnessWeight="1" smearResistance="0.2"/>
                <SkinLayer id="mascara" category="Makeup" mask="lashes.dds" blend="Multiply" smearResistance="0"/>
                <SkinLayer id="rose_tattoo" category="Tattoo" mask="rose.dds" placeable="true" regionMin="0.5 0" regionMax="1 0.5" smearResistance="1"/>
            </SkinLayerCatalog>)" );
            load( R"(<CharacterAppearanceCatalog><CharacterAppearance id="Base" body="body"/></CharacterAppearanceCatalog>)" );
            SW_REQUIRE_TRUE( AppearanceDatabaseTestAccess::finishLoad( _database, _noItems ) );
        }

        void load( const utf8* pXML ) { SW_REQUIRE_TRUE( _database.loadSectionFromDetachedText( pXML, "test" ) ); }

        AppearanceSelection makeSelection() const
        {
            AppearanceSelection selection;
            selection._basePresetID = hashed_string( "Base" );
            AppearanceSlotRequest helm;
            helm._slot            = hashed_string( "Head" );
            helm._bHiddenByPlayer = SW_TRUE;
            selection._listSlot.push_back( helm );
            SkinLayerValue lips;
            lips._layer   = hashed_string( "lipstick" );
            lips._color   = SRGBColor{ 0.8f, 0.05f, 0.1f, 1.0f };
            lips._opacity = 0.75f;
            SkinLayerValue rose;
            rose._layer    = hashed_string( "rose_tattoo" );
            rose._offset   = float2{ 0.7f, 0.25f };
            rose._scale    = float2{ 0.2f, 0.1f };
            rose._rotation = Radians::fromDegrees( 30.0f );
            rose._bMirror  = SW_TRUE;
            selection._listSkinLayer.push_back( lips );
            selection._listSkinLayer.push_back( rose );
            return selection;
        }

        /** @brief 머리 판을 @p version 으로 적은 공유 코드입니다(머리 판 · 선택 비트 · CRC32 — `encode` 와 같은 꼴). */
        string encodeWithVersion( const AppearanceSelection& selection, uint32 version ) const
        {
            BitWriter writer;
            writer.writeBits( version, 8 );
            AppearanceSelectionTestAccess::writeSelection( writer, selection, _database );
            vector<uint8> bytes = writer.releaseBytes();
            const uint32  crc   = Hash::compute<HashAlgorithm::CRC32>( bytes.data(), bytes.size() );
            for ( uint32 byteIndex = 0; byteIndex < 4; ++byteIndex )
            {
                bytes.push_back( static_cast<uint8>( ( crc >> ( byteIndex * 8 ) ) & 0xffu ) );
            }
            return Base64Util::encode( bytes.data(), bytes.size(), Base64Util::Alphabet::URLSafe );
        }
    };
} // namespace

/**
 * @brief [SkinLayerTest] 섞기: 보통은 lerp, 곱하기는 아래 × 층, 오버레이는 어두운 바탕에서 곱하기 · 밝은 바탕에서 스크린이다
 */
SW_TEST_CASE( SkinLayerTest, BlendModesMatchFormula )
{
    const float3 below{ 0.25f, 0.75f, 0.5f };
    const float3 layer{ 0.5f, 0.5f, 1.0f };
    const float3 normal   = SkinSurfaceSampleTestAccess::blend( below, layer, 0.5f, SkinLayerBlend::Normal );
    const float3 multiply = SkinSurfaceSampleTestAccess::blend( below, layer, 1.0f, SkinLayerBlend::Multiply );
    const float3 overlay  = SkinSurfaceSampleTestAccess::blend( below, layer, 1.0f, SkinLayerBlend::Overlay );
    SW_EXPECT_NEAR( 0.375f, normal._x, 1e-6f );
    SW_EXPECT_NEAR( 0.375f, multiply._y, 1e-6f );
    SW_EXPECT_NEAR( 0.25f, overlay._x, 1e-6f ); // 2 × 0.25 × 0.5
    SW_EXPECT_NEAR( 0.75f, overlay._y, 1e-6f ); // 1 − 2 × 0.25 × 0.5
    SW_EXPECT_NEAR( 0.5f, SkinSurfaceSampleTestAccess::blend( below, layer, 0.0f, SkinLayerBlend::Multiply )._z, 1e-6f );
}

/**
 * @brief [SkinLayerTest] 층은 앞이 아래다 — 순서를 바꾸면 결과가 바뀌고, 립스틱의 거칠기 덮어쓰기는 덮임만큼 건다
 */
SW_TEST_CASE( SkinLayerTest, LayerOrderAndMaterialOverrides )
{
    SkinSurfaceSample base;
    base._albedo    = float3{ 0.6f, 0.5f, 0.4f };
    base._roughness = 0.6f;
    SkinSurfaceSample::LayerSample red;
    red._color    = float4{ 1.0f, 0.0f, 0.0f, 1.0f };
    red._coverage = 1.0f;
    SkinSurfaceSample::LayerSample shadow;
    shadow._color                                         = float4{ 0.5f, 0.5f, 0.5f, 1.0f };
    shadow._coverage                                      = 1.0f;
    shadow._blend                                         = SkinLayerBlend::Multiply;
    shadow._roughness                                     = 0.1f;
    shadow._roughnessWeight                               = 0.5f;
    const SkinSurfaceSample::LayerSample arrRedFirst[]    = { red, shadow };
    const SkinSurfaceSample::LayerSample arrShadowFirst[] = { shadow, red };
    const SkinSurfaceSample              redFirst         = base.composite( span<const SkinSurfaceSample::LayerSample>( arrRedFirst, 2 ) );
    const SkinSurfaceSample              shadowFirst      = base.composite( span<const SkinSurfaceSample::LayerSample>( arrShadowFirst, 2 ) );
    SW_EXPECT_NEAR( 0.5f, redFirst._albedo._x, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, shadowFirst._albedo._x, 1e-6f );
    SW_EXPECT_NEAR( 0.35f, redFirst._roughness, 1e-6f ); // lerp(0.6, 0.1, 0.5)
}

/**
 * @brief [SkinLayerTest] 배치: 층 가운데는 층 UV 0.5, 90 도 돌리면 축이 바뀌고, 대칭 짝은 u 를 뒤집은 자리를 같은 층 UV(거울상)로 덮는다
 */
SW_TEST_CASE( SkinLayerTest, PlacementTransformsSkinToLayerUV )
{
    SkinLayerValue value;
    value._offset       = float2{ 0.7f, 0.25f };
    value._scale        = float2{ 0.2f, 0.1f };
    const float2 center = value.toLayerUV( float2{ 0.7f, 0.25f }, false );
    SW_EXPECT_NEAR( 0.5f, center._x, 1e-5f );
    SW_EXPECT_NEAR( 0.5f, center._y, 1e-5f );
    const float2 right = value.toLayerUV( float2{ 0.8f, 0.25f }, false );
    SW_EXPECT_NEAR( 1.0f, right._x, 1e-5f );

    value._rotation      = Radians::fromDegrees( 90.0f );
    const float2 rotated = value.toLayerUV( float2{ 0.7f, 0.30f }, false ); // 돌린 층의 +x 가 피부의 +y 다
    SW_EXPECT_NEAR( 0.75f, rotated._x, 1e-4f );
    SW_EXPECT_NEAR( 0.5f, rotated._y, 1e-4f );

    value._rotation       = Radians{};
    const float2 mirrored = value.toLayerUV( float2{ 0.2f, 0.25f }, true ); // 1 − 0.2 = 0.8 → 층 u 1 → 거울 0
    SW_EXPECT_NEAR( 0.0f, mirrored._x, 1e-5f );

    SkinLayerDef def;
    def._regionMin = float2{ 0.5f, 0.0f };
    def._regionMax = float2{ 1.0f, 0.5f };
    SW_EXPECT_TRUE( def.isInsideRegion( float2{ 0.7f, 0.25f } ) );
    SW_EXPECT_FALSE( def.isInsideRegion( float2{ 0.4f, 0.25f } ) );
}

/**
 * @brief [SkinLayerTest] 프리셋 한 줄: 쓴 칸을 새 값 위에 다시 읽으면 같은 층이고, 초기값과 같은 칸(숨김 · 크기)은 쓰지 않는다
 */
SW_TEST_CASE( SkinLayerTest, PresetLineRoundTripsThroughReflectedParams )
{
    SkinLayerValue value;
    value._layer    = hashed_string( "rose_tattoo" );
    value._color    = SRGBColor{ 0.5f, 0.25f, 0.125f, 1.0f };
    value._opacity  = 0.5f;
    value._offset   = float2{ 0.75f, 0.25f };
    value._rotation = Radians::fromDegrees( 20.0f );
    value._bMirror  = true;
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( "<SkinLayer/>" ) );
    value.writeToXML( document.getRoot() );
    SW_EXPECT_TRUE( document.getRoot().getAttributeText( "hidden" ).empty() );
    SW_EXPECT_TRUE( document.getRoot().getAttributeText( "scale" ).empty() );

    SkinLayerValue    read;
    ValidationContext context( "test" );
    SW_REQUIRE_TRUE( read.readFromXML( document.getRoot(), context, XMLSourceText{ "test", document.getSourceText() } ) );
    SW_EXPECT_FALSE( context.hasError() );
    SW_EXPECT_TRUE( read._layer == value._layer );
    SW_EXPECT_NEAR( 0.25f, read._color._g, 1e-6f );
    SW_EXPECT_NEAR( 0.5f, read._opacity, 1e-6f );
    SW_EXPECT_NEAR( 0.75f, read._offset._x, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, read._scale._x, 1e-6f );
    SW_EXPECT_NEAR( 20.0f, read._rotation.degrees(), 1e-3f );
    SW_EXPECT_TRUE( read._bMirror );
    SW_EXPECT_FALSE( read._bHidden );
}

/**
 * @brief [SkinLayerTest] 번짐: 흐름이 색을 아래로 끌고 묽게 하며, 저항 1 은 아무것도 바꾸지 않고, 씻기가 지운다
 */
SW_TEST_CASE( SkinLayerTest, SmearTransportsDilutesAndRespectsResistance )
{
    SkinLayerSmearState smear;
    smear.initialize( 64 );
    const float2 eye{ 0.4f, 0.4f };
    smear.advect( eye, float2{ 0.0f, 1.0f }, 0.05f, 0.8f, 0.0f, 0.5f );
    SW_EXPECT_TRUE( smear.sampleOffset( eye )._y > 0.0f );
    const float32 dilution = smear.sampleDilution( eye ); // 0.8 × 0.5 × 가운데 칸의 감쇠(칸 중심이 점에서 조금 떨어져 1 보다 작다)
    SW_EXPECT_TRUE( 0.3f < dilution && dilution <= 0.4f );
    SW_EXPECT_NEAR( 0.0f, smear.sampleDilution( float2{ 0.9f, 0.9f } ), 1e-6f );

    SkinLayerSmearState waterproof;
    waterproof.initialize( 64 );
    waterproof.advect( eye, float2{ 0.0f, 1.0f }, 0.05f, 0.8f, 1.0f, 0.5f );
    SW_EXPECT_TRUE( waterproof.isClean() );

    const float2 before = smear.sampleOffset( eye );
    smear.drag( eye, float2{ 1.0f, 0.0f }, 0.05f, 0.5f, 0.5f ); // 닦기 — 묽음은 그대로
    SW_EXPECT_TRUE( smear.sampleOffset( eye )._x > before._x );
    SW_EXPECT_NEAR( dilution, smear.sampleDilution( eye ), 1e-6f );

    smear.clear();
    SW_EXPECT_TRUE( smear.isClean() );
    SW_EXPECT_NEAR( 0.0f, smear.sampleOffset( eye )._y, 1e-6f );
}

/**
 * @brief [SkinLayerTest] 공유 코드 판 3: 층 순서 · 색 · 배치 · 대칭과 플레이어 숨김이 되돌아오고, 해석은 립스틱 색을 견본으로 맞춘다
 */
SW_TEST_CASE_F( SkinLayerSelectionTest, ShareCodeRoundTripsLayersAndHiddenSlots )
{
    const AppearanceSelection selection = makeSelection();
    const string              code      = AppearanceSelection::encode( selection, _database );
    AppearanceSelection       decoded;
    SW_REQUIRE_TRUE( AppearanceSelection::decode( code, _database, decoded ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, decoded._listSkinLayer.size() );
    SW_EXPECT_TRUE( decoded._listSkinLayer[0]._layer == hashed_string( "lipstick" ) );
    SW_EXPECT_TRUE( decoded._listSkinLayer[1]._layer == hashed_string( "rose_tattoo" ) );
    SW_EXPECT_NEAR( 0.75f, decoded._listSkinLayer[0]._opacity, 1.0f / 255.0f );
    SW_EXPECT_NEAR( 30.0f, decoded._listSkinLayer[1]._rotation.degrees(), 0.01f );
    SW_EXPECT_NEAR( 0.2f, decoded._listSkinLayer[1]._scale._x, 1e-3f );
    SW_EXPECT_EQUAL( SW_TRUE, decoded._listSkinLayer[1]._bMirror );
    SW_REQUIRE_EQUAL( size_t{ 1 }, decoded._listSlot.size() );
    SW_EXPECT_EQUAL( SW_TRUE, decoded._listSlot[0]._bHiddenByPlayer );
    SW_EXPECT_EQUAL( code, AppearanceSelection::encode( decoded, _database ) );

    // 받은 값을 다시 맞춰도 같다(전송 정밀도) — 보낸 쪽과 받은 쪽의 굽기가 같다
    SkinLayerValue requantized = decoded._listSkinLayer[1];
    requantized.quantize();
    SW_EXPECT_TRUE( requantized == decoded._listSkinLayer[1] );

    ExpandedAppearance spec;
    spec._bodyVisual              = hashed_string( "body" );
    spec._listSkinLayer           = decoded._listSkinLayer;
    spec._listSkinLayer[0]._color = SRGBColor{ 0.75f, 0.1f, 0.1f, 1.0f };
    ResolvedAppearance resolved;
    ResolvedAppearance::resolve( _database, spec, resolved );
    SW_REQUIRE_EQUAL( size_t{ 2 }, resolved._listSkinLayer.size() );
    SW_EXPECT_NEAR( 0.05f, resolved._listSkinLayer[0]._value._color._g, 1.0f / 255.0f ); // 견본 Red
    SW_EXPECT_NEAR( 1.0f, resolved._listSkinLayer[0]._roughnessWeight, 1e-6f );
    SW_EXPECT_EQUAL( SW_TRUE, resolved._listSkinLayer[1]._bPlaceable );
}

/**
 * @brief [SkinLayerTest] 이 빌드의 판이 아닌 공유 코드는 거절한다
 */
SW_TEST_CASE_F( SkinLayerSelectionTest, ShareCodeOfANewerVersionIsRefused )
{
    AppearanceSelection  decoded;
    const string         futureCode = encodeWithVersion( makeSelection(), AppearanceSelection::kShareCodeVersion + 1 );
    const expected<void> future     = AppearanceSelection::decode( futureCode, _database, decoded );
    SW_EXPECT_FALSE( future );
    SW_EXPECT_EQUAL( string( "unsupported share code version" ), future.has_value() ? string{} : string( future.error().message() ) );
    SW_EXPECT_TRUE( AppearanceSelection::decode( encodeWithVersion( makeSelection(), AppearanceSelection::kShareCodeVersion ), _database, decoded ) );
}

/** @brief [SkinLayerTest] 번짐은 상태로 남는다 — 되살린 격자가 같은 값을 내고, 해상도가 다르면 거절하고 그대로 둔다 */
SW_TEST_CASE( SkinLayerTest, SmearStateRoundTrips )
{
    const float2        eye{ 0.4f, 0.4f };
    SkinLayerSmearState smear;
    smear.initialize( 64 );
    smear.advect( eye, float2{ 0.0f, 1.0f }, 0.05f, 0.8f, 0.0f, 0.5f );
    Archive written;
    smear.writeState( written );

    SkinLayerSmearState restored;
    restored.initialize( 64 );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_FALSE( restored.isClean() );
    SW_EXPECT_TRUE( restored.sampleOffset( eye ) == smear.sampleOffset( eye ) );
    SW_EXPECT_TRUE( restored.sampleDilution( eye ) == smear.sampleDilution( eye ) );

    SkinLayerSmearState coarse;
    coarse.initialize( 32 );
    Archive forCoarse( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( coarse.readState( forCoarse ) );
    SW_EXPECT_TRUE( coarse.isClean() );
}

SW_TEST_FILE_END()
