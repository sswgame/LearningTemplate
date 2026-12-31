// SurfaceTypeCatalog — 엔진 팩의 표면 종류 표가 모든 물리 재질을 덮고, 틀린 표(빈 표 · 겹친 이름 · 표에 없는 물 종류 · 틀린 발자국 도장 · 변형 층 칸 수 없음)는 로드 때 거절한다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Physics/PhysicsSettings.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Serialization/Compose/ReflectedXMLAssetTestAccess.h"

SW_TEST_FILE_BEGIN( TestSurfaceTypeCatalog )

using namespace sw;

/**
 * @brief [SurfaceTypeTest] 엔진 팩의 표는 물리 설정의 모든 재질에 종류를 가진다 — 재질 이름이 곧 종류 이름이라 하나라도 빠지면 그 바닥의 발소리 · 발자국이 사라진다
 */
SW_TEST_CASE( SurfaceTypeTest, ShippedTableCoversPhysicsMaterials )
{
    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    PhysicsSettings settings;
    SW_REQUIRE_TRUE( settings.loadFromAsset( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._physicsSettings.get() } ) );
    for ( const PhysicsMaterialDef& material : settings._listMaterial )
    {
        SW_EXPECT_TRUE_MSG( pTable->findType( material._name ) != nullptr, material._name.c_str() );
    }
    SW_EXPECT_TRUE( pTable->getWaterType()._name == pTable->_waterType );
    // 발자국을 남기는 종류가 적어도 하나 있다(눈) — 시연 씬과 시나리오가 그 종류를 밟는다.
    const TagContainer          noTags;
    const SurfaceTypeDef* const pSnow = pTable->findType( "Snow" );
    const SurfaceTypeDef* const pSand = pTable->findType( "Sand" );
    SW_REQUIRE_NOT_NULL( pSnow );
    SW_REQUIRE_NOT_NULL( pSand );
    const SurfaceReactionDef* const pSnowStep = pSnow->findReaction( SurfaceEvent::Footstep, false, noTags, SurfaceContact{} );
    const SurfaceReactionDef* const pSandStep = pSand->findReaction( SurfaceEvent::Footstep, false, noTags, SurfaceContact{} );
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
    const SurfaceReactionDef* const pWaterStep = pTable->getWaterType().findReaction( SurfaceEvent::Footstep, false, noTags, SurfaceContact{} );
    SW_REQUIRE_NOT_NULL( pWaterStep );
    SW_EXPECT_TRUE( pWaterStep->_effect.isSet() );
    SW_EXPECT_TRUE( pWaterStep->_feetWetness > 0.0f );
    SW_EXPECT_TRUE( pTable->_wetFeetSteps > 0 );
    // 물을 디딘 발은 수면에 물결도 낸다 — 표의 속도는 변형 층의 칸 크기가 풀 수 있는 값이다(풀 수 없으면 읽기가 거절한다).
    SW_EXPECT_TRUE( pWaterStep->_ripple.isSet() );
    SW_EXPECT_TRUE( pTable->_rippleSpeed > 0.0f );
}

/** @brief [SurfaceTypeTest] 표는 반응 줄의 효과 · 데칼을 함께 읽을 에셋으로 적는다 — 빠지면 첫 발걸음 · 첫 충돌의 프레임이 그것을 동기로 읽는다 */
SW_TEST_CASE( SurfaceTypeTest, ShippedTableListsReactionAssets )
{
    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    if constexpr ( build::kWithClientCode == false )
        return; // 서버는 효과 · 데칼을 읽지 않아 목록에 없다
    vector<string> listPath;
    pTable->collectReferencedAssetPaths( listPath );
    uint32 assetCount = 0;
    for ( const SurfaceTypeDef& type : pTable->_listType )
    {
        if ( type.hasZoneProfile() )
            SW_EXPECT_TRUE_MSG( VectorUtil::contains( listPath, type._zoneProfile.path() ), type._zoneProfile.path().c_str() );
        for ( const SurfaceReactionDef& reaction : type._listReaction )
        {
            if ( reaction._effect.isSet() )
            {
                ++assetCount;
                SW_EXPECT_TRUE_MSG( VectorUtil::contains( listPath, reaction._effect.get() ), reaction._effect.get().c_str() );
            }
            if ( reaction._decal.empty() == false )
            {
                ++assetCount;
                SW_EXPECT_TRUE_MSG( VectorUtil::contains( listPath, reaction._decal.path() ), reaction._decal.path().c_str() );
            }
        }
    }
    SW_EXPECT_TRUE( assetCount > 0 );
}

/**
 * @brief [SurfaceTypeTest] 표는 젖음 파라미터 묶음도 함께 읽을 에셋으로 적고, 그 캐시는 미리 읽기에 고정을 내준다 — 빠지면 첫 `readGroundWetness` 가 게임 스레드에서 읽었다
 */
SW_TEST_CASE( SurfaceTypeTest, WetnessCollectionIsListedAndPinned )
{
    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const string   wetnessPath = pTable->_wetnessCollection.get();
    vector<string> listPath;
    pTable->collectReferencedAssetPaths( listPath );
    SW_EXPECT_TRUE( VectorUtil::contains( listPath, wetnessPath ) );

    AssetManager&  assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    const AssetPin pin    = assets.getCacheRegistry().pinAsset( wetnessPath );
    SW_REQUIRE_TRUE( pin._pLoad != nullptr );
    pin._pLoad->wait();
    SW_EXPECT_TRUE( pin._pLoad->getState() == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( assets.getAssetCache<AssetCache<MaterialParameterCollectionCachePolicy>>().findLive( AssetID{ wetnessPath } ) != nullptr );
}

/**
 * @brief [SurfaceTypeTest] 엔진 표의 액체(Water · Sea)는 태그 없는 탄과 떨어진 강체도 튀김과 물결로 받는다. 태그 없는 탄은 수면을 지나가고(결과 Default), 화살은 제 줄이 먼저다
 * @details 변이: 태그 없는 줄이 빠지면 배포 포탑의 탄이 수면에 아무 흔적도 내지 않고, 태그 줄보다 위에 오면 화살의 물수제비 · 잠김이 사라진다.
 */
SW_TEST_CASE( SurfaceTypeTest, ShippedWaterRipplesUnderShotsAndBodies )
{
    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const TagContainer noTags;
    for ( const utf8* pName : { "Water", "Sea" } )
    {
        const SurfaceTypeDef* const pType = pTable->findType( hashed_string{ pName } );
        SW_REQUIRE_NOT_NULL( pType );
        const SurfaceReactionDef* const pShot = pType->findReaction( SurfaceEvent::ProjectileHit, false, noTags, SurfaceContact{} );
        SW_REQUIRE_NOT_NULL( pShot );
        SW_EXPECT_TRUE( pShot->_result == SurfaceProjectileResult::Default );
        SW_EXPECT_TRUE( pShot->_ripple.isSet() );
        SW_EXPECT_TRUE( pShot->_effect.isSet() );
        const SurfaceReactionDef* const pBody = pType->findReaction( SurfaceEvent::Impact, false, noTags, SurfaceContact{} );
        SW_REQUIRE_NOT_NULL( pBody );
        SW_EXPECT_TRUE( pBody->_ripple.isSet() );
        SW_EXPECT_TRUE( pBody->_effect.isSet() );
    }
    const TagContainer              arrow{ "Ammo.Arrow"_tag };
    const SurfaceReactionDef* const pArrow = pTable->getWaterType().findReaction( SurfaceEvent::ProjectileHit, false, arrow, SurfaceContact{} );
    SW_REQUIRE_NOT_NULL( pArrow );
    SW_EXPECT_TRUE( pArrow->_result == SurfaceProjectileResult::Sink );
}

/**
 * @brief [SurfaceTypeTest] 같은 흙이라도 땅이 젖으면 젖은 줄이 맞는다 — 마른 땅 · 젖은 줄이 없는 종류는 마른 줄이다(엔진 표의 Mud 와 Ice)
 */
SW_TEST_CASE( SurfaceTypeTest, WetGroundSelectsTheWetResponse )
{
    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const TagContainer          noTags;
    const SurfaceTypeDef* const pWetType = pTable->findType( "Mud" );
    SW_REQUIRE_NOT_NULL( pWetType );
    const SurfaceReactionDef* const pWet = pWetType->findReaction( SurfaceEvent::Footstep, true, noTags, SurfaceContact{} );
    const SurfaceReactionDef* const pDry = pWetType->findReaction( SurfaceEvent::Footstep, false, noTags, SurfaceContact{} );
    SW_REQUIRE_NOT_NULL( pWet );
    SW_REQUIRE_NOT_NULL( pDry );
    SW_EXPECT_TRUE( pWet->_bWet );
    SW_EXPECT_FALSE( pDry->_bWet );
    // 음성 대조 — 발걸음 줄이 없는 종류(얼음)는 젖어도 반응이 없다(금속은 젖으면 작은 물튀김이 있다)
    const SurfaceTypeDef* const pIce = pTable->findType( "Ice" );
    SW_REQUIRE_NOT_NULL( pIce );
    SW_EXPECT_TRUE( pIce->findReaction( SurfaceEvent::Footstep, true, noTags, SurfaceContact{} ) == nullptr );
}

/**
 * @brief [SurfaceTypeTest] 반응 표는 사건마다 위에서 처음 맞는 줄 하나다 — 태그 줄은 부른 쪽이 태그를 모두 가질 때만, 젖은 줄은 젖은 땅에서만 맞고, 줄이 없는 사건은 반응이 없다
 * @details 변이: 사건을 보지 않으면 발걸음이 탄 맞음 줄을, 태그를 보지 않으면 보통 탄이 소이탄 줄을 받아 진다.
 */
SW_TEST_CASE( SurfaceTypeTest, ReactionTablePicksTheFirstMatchingRow )
{
    const auto makeRow = []( const char* pName, SurfaceEvent event, bool bWet, const char* pRequiredTag )
    {
        SurfaceReactionDef row;
        row._name  = hashed_string( pName );
        row._event = event;
        row._bWet  = bWet;
        if ( pRequiredTag != nullptr )
            row._listRequiredTag.push_back( test::TestRunner::declareTestTag( pRequiredTag ) );
        return row;
    };
    SurfaceTypeDef type;
    type._name = hashed_string( "Flesh" );
    type._listReaction.push_back( makeRow( "hitIncendiary", SurfaceEvent::ProjectileHit, false, "Ammo.Incendiary" ) );
    type._listReaction.push_back( makeRow( "hit", SurfaceEvent::ProjectileHit, false, nullptr ) );
    type._listReaction.push_back( makeRow( "wetStep", SurfaceEvent::Footstep, true, nullptr ) );
    type._listReaction.push_back( makeRow( "step", SurfaceEvent::Footstep, false, nullptr ) );

    const TagContainer taggedShot{ "Ammo.Rifle"_tag, "Ammo.Incendiary"_tag };
    const TagContainer rifle{ "Ammo.Rifle"_tag };
    const auto         findName = [&type]( SurfaceEvent event, bool bWet, const TagContainer& tags )
    {
        const SurfaceReactionDef* const pRow = type.findReaction( event, bWet, tags, SurfaceContact{} );
        return pRow != nullptr ? pRow->_name : hashed_string{};
    };
    SW_EXPECT_TRUE( findName( SurfaceEvent::ProjectileHit, false, taggedShot ) == hashed_string( "hitIncendiary" ) );
    SW_EXPECT_TRUE( findName( SurfaceEvent::ProjectileHit, false, rifle ) == hashed_string( "hit" ) );
    SW_EXPECT_TRUE( findName( SurfaceEvent::Footstep, true, rifle ) == hashed_string( "wetStep" ) );
    SW_EXPECT_TRUE( findName( SurfaceEvent::Footstep, false, rifle ) == hashed_string( "step" ) );
    SW_EXPECT_TRUE( type.findReaction( SurfaceEvent::Impact, false, rifle, SurfaceContact{} ) == nullptr );
}

/**
 * @brief [SurfaceTypeTest] 탄 맞음 줄은 입사각 · 속도 범위와 확률을 통과해야 맞고, 떨어지면 다음 줄이 받는다. 확률은 씨앗이 같으면 결과가 같다
 */
SW_TEST_CASE( SurfaceTypeTest, ProjectileRowConditionsAndSeededChance )
{
    SurfaceReactionDef skip;
    skip._name     = hashed_string( "skip" );
    skip._event    = SurfaceEvent::ProjectileHit;
    skip._result  = SurfaceProjectileResult::Bounce;
    skip._minAngle = Radians::fromDegrees( 70.0f );
    skip._minSpeed = 20.0f;
    SurfaceReactionDef half;
    half._name    = hashed_string( "half" );
    half._event   = SurfaceEvent::ProjectileHit;
    half._result = SurfaceProjectileResult::Stick;
    half._chance  = 0.5f;
    SurfaceReactionDef never = half;
    never._name              = hashed_string( "never" );
    never._chance            = 0.0f;
    SurfaceTypeDef type;
    type._name = hashed_string( "Water" );
    type._listReaction.push_back( skip );
    type._listReaction.push_back( never );
    type._listReaction.push_back( half );

    const TagContainer noTags;
    const float3       up{ 0.0f, 1.0f, 0.0f };
    const float3       shallow{ 30.0f, -5.0f, 0.0f }; // 법선과 80.5 도, 30.4 m/s
    const float3       direct{ 5.0f, -30.0f, 0.0f };   // 9.5 도
    const float3       slow{ 6.0f, -1.0f, 0.0f };     // 80.5 도, 6.1 m/s
    SW_EXPECT_NEAR( 80.54f, SurfaceContact::make( shallow, up, 1 )._angle, 0.1f );
    const auto findName = [&]( const float3& velocity, uint32 seed )
    {
        const SurfaceReactionDef* const pRow = type.findReaction( SurfaceEvent::ProjectileHit, false, noTags, SurfaceContact::make( velocity, up, seed ) );
        return pRow != nullptr ? pRow->_name : hashed_string{};
    };
    uint32 stuckCount = 0;
    for ( uint32 seed = 1; seed <= 200; ++seed )
    {
        SW_EXPECT_TRUE( findName( shallow, seed ) == hashed_string( "skip" ) );
        const hashed_string first = findName( direct, seed );
        SW_EXPECT_TRUE( first == findName( direct, seed ) );
        SW_EXPECT_TRUE( first != hashed_string( "never" ) );
        SW_EXPECT_TRUE( findName( slow, seed ) != hashed_string( "skip" ) );
        stuckCount += first == hashed_string( "half" ) ? 1u : 0u;
    }
    SW_EXPECT_TRUE( 60 < stuckCount && stuckCount < 140 ); // 확률 0.5 를 200 번 뽑았다
}

namespace
{
    struct BrokenSurfaceTypeTable
    {
        const utf8* _pXML;
        const utf8* _pExpectedID;
    };

    const BrokenSurfaceTypeTable kArrBrokenSurfaceTypeTable[] = {
        {                                                                                                                                                                                                                                                                R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType></_listType></SurfaceTypeCatalog>)","Surface.TypeTableEmpty"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     },
        {                                                                                                                                                                                                  R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"/><SurfaceTypeDef _name="water"/></_listType></SurfaceTypeCatalog>)",
         "Surface.TypeDuplicate"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                },
        {                                                                                                                                                                                                                                  R"(<SurfaceTypeCatalog _waterType="Lake" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"/></_listType></SurfaceTypeCatalog>)", "Surface.WaterTypeUnknown"},
        {                                    R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"/><SurfaceTypeDef _name="Snow"><_listReaction><SurfaceReactionDef _name="step"><_footprint _shape="Print" _size="0.1,0.2" _depth="0.05"/></SurfaceReactionDef></_listReaction></SurfaceTypeDef></_listType></SurfaceTypeCatalog>)",
         "Surface.StampFillMissing"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             },
        {                                                                                                                                                                                                                  R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water" _moveScale="5"/></_listType></SurfaceTypeCatalog>)",
         "Serialization.ValueOutOfRange"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        },
        {                                                  R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"/><SurfaceTypeDef _name="Mud"><_listReaction><SurfaceReactionDef _name="step"><_footprint _depth="0.05" _fillSpeed="0.01"/></SurfaceReactionDef></_listReaction></SurfaceTypeDef></_listType></SurfaceTypeCatalog>)",
         "Surface.StampSizeMissing"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             },
        {R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"/><SurfaceTypeDef _name="Mud"><_listReaction><SurfaceReactionDef _name="wetStep" _bWet="true"><_footprint _size="0.1,0.2" _depth="0.05" _rimHeight="0.01" _fillSpeed="0.01"/></SurfaceReactionDef></_listReaction></SurfaceTypeDef></_listType></SurfaceTypeCatalog>)",
         "Surface.StampRimHalf"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 },
        {                                                                                                                                                                                                                                   R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"/></_listType></SurfaceTypeCatalog>)",
         "Surface.WetPrintSizeMissing"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          },
        {                                                                                                       R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"><_listReaction><SurfaceReactionDef _name="hit" _event="ProjectileHit" _feetWetness="0.5"/></_listReaction></SurfaceTypeDef></_listType></SurfaceTypeCatalog>)",
         "Surface.ReactionFootOnlyField"                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        },
        {R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"><_listReaction><SurfaceReactionDef _name="step" _chance="0.5"/></_listReaction></SurfaceTypeDef></_listType></SurfaceTypeCatalog>)",
         "Surface.ReactionProjectileOnlyField"},
        {R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"><_listReaction><SurfaceReactionDef _name="step"><_ripple _depth="0.03"/></SurfaceReactionDef></_listReaction></SurfaceTypeDef></_listType></SurfaceTypeCatalog>)",
         "Surface.RippleHalf"},
        {R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"><_listReaction><SurfaceReactionDef _name="roll" _event="Roll"><_ripple _depth="0.03" _radius="0.2"/></SurfaceReactionDef></_listReaction></SurfaceTypeDef></_listType></SurfaceTypeCatalog>)",
         "Surface.ReactionRippleField"},
        {R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="2048" _deformExtent="1" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4" _rippleSpeed="4"><_listType><SurfaceTypeDef _name="Water"/></_listType></SurfaceTypeCatalog>)",
         "Surface.RippleSpeedUnstable"},
    };
} // namespace

/**
 * @brief [SurfaceTypeTest] 틀린 표는 로드 시점에 오류다 — 빈 표, 겹친 이름(대소문자 무시), 표에 없는 물 종류, 메워지지 않는 · 크기 없는 · 테두리 반쪽 발자국 도장(마른 · 젖은 반응 모두),
 *        범위 밖 이동 계수, 크기 없는 젖은 자국, 반쪽 물결 · 끌림 · 구름 줄의 물결 · 칸 크기가 풀 수 없는 물결 속도.
 *        실패하면 표가 비어 코드 폴백이 없다
 */
SW_TEST_CASE_EACH( SurfaceTypeTest, BrokenTableIsRejectedAtLoad, kArrBrokenSurfaceTypeTable )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "broken.surfacetypes.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, param._pXML ).has_value() );
    SW_EXPECT_LOG( param._pExpectedID );
    SurfaceTypeCatalog table;
    SW_EXPECT_FALSE_MSG( ReflectedXMLAssetTestAccess::loadFromFile( table, path ), param._pXML );
    SW_EXPECT_TRUE( table._listType.empty() );
}

SW_TEST_FILE_END()
