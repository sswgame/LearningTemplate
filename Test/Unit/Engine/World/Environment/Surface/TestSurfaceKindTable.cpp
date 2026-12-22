// SurfaceKindTable — 엔진 팩의 표면 종류 표가 모든 물리 재질을 덮고, 틀린 표(빈 표 · 겹친 이름 · 표에 없는 물 종류 · 틀린 발자국 도장 · 변형 격자 칸 없음)는 로드 때 거절한다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/World/Environment/Surface/SurfaceKindTable.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestSurfaceKindTable )

using namespace sw;

/**
 * @brief [SurfaceKindTest] 엔진 팩의 표는 물리 설정의 모든 재질에 종류를 가진다 — 재질 이름이 곧 종류 이름이라 하나라도 빠지면 그 바닥의 발소리 · 발자국이 사라진다
 */
SW_TEST_CASE( SurfaceKindTest, ShippedTableCoversPhysicsMaterials )
{
    const SharedAssetRef<SurfaceKindTable> pTable = SurfaceKindTable::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    PhysicsSettings settings;
    SW_REQUIRE_TRUE( settings.loadFromAsset( AssetID{ PhysicsSubsystem::kSettingsPath } ) );
    for ( const PhysicsMaterialDef& material : settings._listMaterial )
    {
        SW_EXPECT_TRUE_MSG( pTable->findKind( material._name ) != nullptr, material._name.c_str() );
    }
    SW_EXPECT_TRUE( pTable->getWaterKind()._name == pTable->_waterKind );
    // 발자국을 남기는 종류가 적어도 하나 있다(눈) — 시연 씬과 시나리오가 그 종류를 밟는다.
    const TagContainer          noTags;
    const SurfaceKindDef* const pSnow = pTable->findKind( "Snow" );
    const SurfaceKindDef* const pSand = pTable->findKind( "Sand" );
    SW_REQUIRE_NOT_NULL( pSnow );
    SW_REQUIRE_NOT_NULL( pSand );
    const SurfaceReactionDef* const pSnowStep = pSnow->findReaction( SurfaceEvent::Footstep, false, noTags );
    const SurfaceReactionDef* const pSandStep = pSand->findReaction( SurfaceEvent::Footstep, false, noTags );
    SW_REQUIRE_NOT_NULL( pSnowStep );
    SW_REQUIRE_NOT_NULL( pSandStep );
    SW_EXPECT_TRUE( pSnowStep->_footprint.isSet() );
    SW_EXPECT_TRUE( pSnowStep->_footprint._fillSpeed > 0.0f );
    // 눈은 모래보다 깊고 느리게 메워진다(종류마다 도장 데이터 — 코드에 지형 이름이 없다).
    SW_EXPECT_TRUE( pSnowStep->_footprint._depth > pSandStep->_footprint._depth );
    SW_EXPECT_TRUE( pSnowStep->_footprint._fillSpeed < pSandStep->_footprint._fillSpeed );
    SW_EXPECT_TRUE( pTable->_deformResolution > 0 && pTable->_deformExtent > 0.0f && pTable->_deformDepthRange >= pSnowStep->_footprint._depth );
    SW_EXPECT_TRUE( pSnow->_moveScale < 1.0f );
    // 물은 튀고 발을 적신다 — 물에서 나온 발이 마른 땅에 젖은 자국을 남긴다.
    const SurfaceReactionDef* const pWaterStep = pTable->getWaterKind().findReaction( SurfaceEvent::Footstep, false, noTags );
    SW_REQUIRE_NOT_NULL( pWaterStep );
    SW_EXPECT_TRUE( pWaterStep->_effect.isSet() );
    SW_EXPECT_TRUE( pWaterStep->_feetWetness > 0.0f );
    SW_EXPECT_TRUE( pTable->_wetFeetSteps > 0 );
}

/**
 * @brief [SurfaceKindTest] 같은 흙이라도 땅이 젖으면 젖은 줄이 맞는다 — 마른 땅 · 젖은 줄이 없는 종류는 마른 줄이다(엔진 표의 Mud 와 Ice)
 */
SW_TEST_CASE( SurfaceKindTest, WetGroundSelectsTheWetResponse )
{
    const SharedAssetRef<SurfaceKindTable> pTable = SurfaceKindTable::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const TagContainer          noTags;
    const SurfaceKindDef* const pWetKind = pTable->findKind( "Mud" );
    SW_REQUIRE_NOT_NULL( pWetKind );
    const SurfaceReactionDef* const pWet = pWetKind->findReaction( SurfaceEvent::Footstep, true, noTags );
    const SurfaceReactionDef* const pDry = pWetKind->findReaction( SurfaceEvent::Footstep, false, noTags );
    SW_REQUIRE_NOT_NULL( pWet );
    SW_REQUIRE_NOT_NULL( pDry );
    SW_EXPECT_TRUE( pWet->_bWet );
    SW_EXPECT_FALSE( pDry->_bWet );
    // 음성 대조 — 발걸음 줄이 없는 종류(얼음)는 젖어도 반응이 없다(금속은 젖으면 작은 물튀김이 있다)
    const SurfaceKindDef* const pIce = pTable->findKind( "Ice" );
    SW_REQUIRE_NOT_NULL( pIce );
    SW_EXPECT_TRUE( pIce->findReaction( SurfaceEvent::Footstep, true, noTags ) == nullptr );
}

/**
 * @brief [SurfaceKindTest] 반응 표는 사건마다 위에서 처음 맞는 줄 하나다 — 태그 줄은 부른 쪽이 태그를 모두 가질 때만, 젖은 줄은 젖은 땅에서만 맞고, 줄이 없는 사건은 반응이 없다
 * @details 변이: 사건을 보지 않으면 발걸음이 탄 맞음 줄을, 태그를 보지 않으면 보통 탄이 소이탄 줄을 받아 진다.
 */
SW_TEST_CASE( SurfaceKindTest, ReactionTablePicksTheFirstMatchingRow )
{
    const auto makeRow = []( const char* pName, SurfaceEvent event, bool bWet, const char* pRequiredTag )
    {
        SurfaceReactionDef row;
        row._name  = hashed_string( pName );
        row._event = event;
        row._bWet  = bWet;
        if ( pRequiredTag != nullptr )
            row._listRequiredTag.push_back( test::declareTestTag( pRequiredTag ) );
        return row;
    };
    SurfaceKindDef kind;
    kind._name = hashed_string( "Flesh" );
    kind._listReaction.push_back( makeRow( "hitIncendiary", SurfaceEvent::ProjectileHit, false, "Ammo.Incendiary" ) );
    kind._listReaction.push_back( makeRow( "hit", SurfaceEvent::ProjectileHit, false, nullptr ) );
    kind._listReaction.push_back( makeRow( "wetStep", SurfaceEvent::Footstep, true, nullptr ) );
    kind._listReaction.push_back( makeRow( "step", SurfaceEvent::Footstep, false, nullptr ) );

    const TagContainer taggedShot{ "Ammo.Rifle"_tag, "Ammo.Incendiary"_tag };
    const TagContainer rifle{ "Ammo.Rifle"_tag };
    const auto         findName = [&kind]( SurfaceEvent event, bool bWet, const TagContainer& tags )
    {
        const SurfaceReactionDef* const pRow = kind.findReaction( event, bWet, tags );
        return pRow != nullptr ? pRow->_name : hashed_string{};
    };
    SW_EXPECT_TRUE( findName( SurfaceEvent::ProjectileHit, false, taggedShot ) == hashed_string( "hitIncendiary" ) );
    SW_EXPECT_TRUE( findName( SurfaceEvent::ProjectileHit, false, rifle ) == hashed_string( "hit" ) );
    SW_EXPECT_TRUE( findName( SurfaceEvent::Footstep, true, rifle ) == hashed_string( "wetStep" ) );
    SW_EXPECT_TRUE( findName( SurfaceEvent::Footstep, false, rifle ) == hashed_string( "step" ) );
    SW_EXPECT_TRUE( kind.findReaction( SurfaceEvent::Impact, false, rifle ) == nullptr );
}

namespace
{
    struct BrokenSurfaceKindTable
    {
        const utf8* _pXML;
        const utf8* _pExpectedID;
    };

    const BrokenSurfaceKindTable kArrBrokenSurfaceKindTable[] = {
        {                                                                                                                                                                                                                                                                R"(<SurfaceKindTable _waterKind="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind></_listKind></SurfaceKindTable>)","Surface.KindTableEmpty"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     },
        {                                                                                                                                                                                                  R"(<SurfaceKindTable _waterKind="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind><SurfaceKindDef _name="Water"/><SurfaceKindDef _name="water"/></_listKind></SurfaceKindTable>)",
         "Surface.KindDuplicate"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                },
        {                                                                                                                                                                                                                                  R"(<SurfaceKindTable _waterKind="Lake" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind><SurfaceKindDef _name="Water"/></_listKind></SurfaceKindTable>)", "Surface.WaterKindUnknown"},
        {                                    R"(<SurfaceKindTable _waterKind="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind><SurfaceKindDef _name="Water"/><SurfaceKindDef _name="Snow"><_listReaction><SurfaceReactionDef _name="step"><_footprint _shape="Print" _size="0.1,0.2" _depth="0.05"/></SurfaceReactionDef></_listReaction></SurfaceKindDef></_listKind></SurfaceKindTable>)",
         "Surface.StampFillMissing"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             },
        {                                                                                                                                                                                                                  R"(<SurfaceKindTable _waterKind="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind><SurfaceKindDef _name="Water" _moveScale="5"/></_listKind></SurfaceKindTable>)",
         "Serialization.ValueOutOfRange"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        },
        {                                                  R"(<SurfaceKindTable _waterKind="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind><SurfaceKindDef _name="Water"/><SurfaceKindDef _name="Mud"><_listReaction><SurfaceReactionDef _name="step"><_footprint _depth="0.05" _fillSpeed="0.01"/></SurfaceReactionDef></_listReaction></SurfaceKindDef></_listKind></SurfaceKindTable>)",
         "Surface.StampSizeMissing"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             },
        {R"(<SurfaceKindTable _waterKind="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind><SurfaceKindDef _name="Water"/><SurfaceKindDef _name="Mud"><_listReaction><SurfaceReactionDef _name="wetStep" _bWet="true"><_footprint _size="0.1,0.2" _depth="0.05" _rimHeight="0.01" _fillSpeed="0.01"/></SurfaceReactionDef></_listReaction></SurfaceKindDef></_listKind></SurfaceKindTable>)",
         "Surface.StampRimHalf"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 },
        {                                                                                                                                                                                                                                   R"(<SurfaceKindTable _waterKind="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind><SurfaceKindDef _name="Water"/></_listKind></SurfaceKindTable>)",
         "Surface.WetPrintSizeMissing"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          },
        {                                                                                                       R"(<SurfaceKindTable _waterKind="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind><SurfaceKindDef _name="Water"><_listReaction><SurfaceReactionDef _name="hit" _event="ProjectileHit" _feetWetness="0.5"/></_listReaction></SurfaceKindDef></_listKind></SurfaceKindTable>)",
         "Surface.ReactionFootOnlyField"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        },
    };
} // namespace

/**
 * @brief [SurfaceKindTest] 틀린 표는 로드 시점에 오류다 — 빈 표, 겹친 이름(대소문자 무시), 표에 없는 물 종류, 메워지지 않는 · 크기 없는 · 테두리 반쪽 발자국 도장(마른 · 젖은 반응 모두),
 *        범위 밖 이동 계수, 크기 없는 젖은 자국.
 *        실패하면 표가 비어 코드 폴백이 없다
 */
SW_TEST_CASE_EACH( SurfaceKindTest, BrokenTableIsRejectedAtLoad, kArrBrokenSurfaceKindTable )
{
    const AbsolutePath path = test::makeScratchPath( "broken.surfacekinds.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, param._pXML ).has_value() );
    SW_EXPECT_LOG( param._pExpectedID );
    SurfaceKindTable table;
    SW_EXPECT_FALSE_MSG( table.loadFromDiskFile( path ), param._pXML );
    SW_EXPECT_TRUE( table._listKind.empty() );
}

SW_TEST_FILE_END()
