/**
 * @file TestMaterialChangeHistorySubsystem.cpp
 * @brief 머티리얼 변경 기록 테스트 — 겹쳐 세기 · 상한 · 첫 지정 제외 · 바꾼 코드 고르기, 그리고 머티리얼 · 인스턴스 · 메시의 세터가 앞뒤 값을 알리는지(nogpu).
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Dev/Tools/Client/Render/MaterialChangeHistorySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMaterialChangeHistorySubsystem )

using namespace sw;

namespace
{
    /** @struct MaterialChangeHistorySubsystemTestAccess @brief `MaterialChangeHistorySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialChangeHistorySubsystemTestAccess
    {
        static constexpr const utf8* kFindCallerLine = "findCallerLine";

        static string_view findCallerLine( string_view stackText ) { return test::ReflectedMethod<string_view( string_view )>::callStatic<MaterialChangeHistorySubsystem>( kFindCallerLine, stackText ); }
    };

    struct MaterialChangeHistoryTestUtil
    {
        static constexpr const utf8* kMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Tracked" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_roughness" type="Range" defaultValue="1" min="0.0" max="1.0"/>
 </_properties>
 <_permutations quality="High" shaderLOD="300" usage="StaticMesh">
  <_staticSwitches>
   <item name="Detail" keyword="MATERIAL_DETAIL" keywordOff="MATERIAL_PLAIN" bEnabled="0" bShaderFeature="0"/>
  </_staticSwitches>
 </_permutations>
</MaterialDef>
)";

        static MaterialChange makeChange( const void* pOwner, string_view previous, string_view current )
        {
            MaterialChange change{};
            change._pOwner    = pOwner;
            change._ownerName = "Tracked";
            change._name      = hashed_string( "_roughness" );
            change._previous  = previous;
            change._current   = current;
            return change;
        }

        /** @brief 엔진 기록부의 가장 최근 줄입니다. 줄이 없으면 빈 줄입니다. */
        static MaterialChangeHistorySubsystem::Record takeLatest( MaterialChangeHistorySubsystem& history )
        {
            vector<MaterialChangeHistorySubsystem::Record> listRecord;
            history.copyRecords( listRecord );
            history.clear();
            return listRecord.empty() ? MaterialChangeHistorySubsystem::Record{} : listRecord.front();
        }
    };

    /** @brief 엔진 기록부를 켜고, 범위 끝에서 끄고 비웁니다(다른 케이스의 세터가 스택을 잡지 않게). */
    class ScopedMaterialRecording
    {
    public:
        explicit ScopedMaterialRecording( MaterialChangeHistorySubsystem& history )
            : _history{ history }
        {
            _history.clear();
            _history.setRecording( true );
        }
        ~ScopedMaterialRecording()
        {
            _history.setRecording( false );
            _history.clear();
        }
        ScopedMaterialRecording( const ScopedMaterialRecording& )            = delete;
        ScopedMaterialRecording& operator=( const ScopedMaterialRecording& ) = delete;

    private:
        MaterialChangeHistorySubsystem& _history;
    };
} // namespace

/**
 * @brief [MaterialChangeHistoryTest] 같은 자리의 되풀이는 한 줄에 겹치고(마지막 앞뒤 값), 다른 객체는 새 줄이다. 처음 지정한 머티리얼은 적지 않는다
 * @details 변이: 겹치지 않으면 애니메이션 하나가 기록 전체를 밀어낸다 — 줄 수 단언이 진다.
 */
SW_TEST_CASE( MaterialChangeHistoryTest, RepeatedChangesFromOnePlaceShareARecord )
{
    using Util = MaterialChangeHistoryTestUtil;
    MaterialChangeHistorySubsystem history;
    const int32                    arrOwner[2]{};
    const utf8* const              arrValue[4]{ "1", "0.75", "0.5", "0.25" };
    // 같은 자리는 반환 주소로 견준다 — 컴파일러가 세 걸음을 펼치면 호출 자리가 셋이 된다. https://clang.llvm.org/docs/LanguageExtensions.html#loop-unrolling
#if defined( SW_COMPILER_CLANG )
    #pragma clang loop unroll( disable )
#endif
    for ( uint32 step = 0; step < 3; ++step )
    {
        history.getMaterialChangeListener().recordMaterialChange( Util::makeChange( &arrOwner[0], arrValue[step], arrValue[step + 1] ) );
    }
    history.getMaterialChangeListener().recordMaterialChange( Util::makeChange( &arrOwner[1], "1", "0" ) );
    MaterialChange firstAssignment = Util::makeChange( &arrOwner[0], "", "Tracked" );
    firstAssignment._type          = MaterialChangeType::Material;
    history.getMaterialChangeListener().recordMaterialChange( firstAssignment );

    vector<MaterialChangeHistorySubsystem::Record> listRecord;
    history.copyRecords( listRecord );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRecord.size() );
    SW_EXPECT_TRUE( listRecord[0]._pOwner == &arrOwner[1] ); // 최근 것이 앞이다
    SW_EXPECT_EQUAL( 3u, listRecord[1]._count );
    SW_EXPECT_EQUAL( string( "0.5" ), listRecord[1]._previous );
    SW_EXPECT_EQUAL( string( "0.25" ), listRecord[1]._current );
}

/** @brief [MaterialChangeHistoryTest] 상한을 넘으면 가장 오래전에 바뀐 줄이 밀린다 */
SW_TEST_CASE( MaterialChangeHistoryTest, FullHistoryDropsTheOldestRecord )
{
    using Util = MaterialChangeHistoryTestUtil;
    MaterialChangeHistorySubsystem history;
    const vector<uint8>            listOwner( MaterialChangeHistorySubsystem::kCapacity + 1 );
    for ( const uint8& owner : listOwner )
    {
        history.getMaterialChangeListener().recordMaterialChange( Util::makeChange( &owner, "1", "0" ) );
    }
    vector<MaterialChangeHistorySubsystem::Record> listRecord;
    history.copyRecords( listRecord );
    SW_REQUIRE_EQUAL( static_cast<size_t>( MaterialChangeHistorySubsystem::kCapacity ), listRecord.size() );
    SW_EXPECT_TRUE( listRecord.front()._pOwner == &listOwner.back() );
    SW_EXPECT_TRUE( listRecord.back()._pOwner == &listOwner[1] );
    SW_EXPECT_EQUAL( 1u, listRecord.front()._count );
}

/** @brief [MaterialChangeHistoryTest] 바꾼 코드는 세터 · 기록 프레임을 지난 첫 프레임이다. 심볼을 풀지 못한 글이면 비었다 */
SW_TEST_CASE( MaterialChangeHistoryTest, CallerIsTheFirstFrameOutsideTheSetters )
{
    const string_view stackText = "  [0] sw::MaterialChangeHistorySubsystem::record (MaterialChangeHistorySubsystem.cpp:60)\n"
                                  "  [1] sw::ScopedMaterialChange<x>::~ScopedMaterialChange<x> (IMaterialChangeListener.h:87)\n"
                                  "  [2] sw::MaterialInstance::setParameter (MaterialInstance.cpp:480)\n"
                                  "  [3] sw::HitFlashComponent::onTick (HitFlashComponent.cpp:41)\n"
                                  "  [4] sw::World::tick (World.cpp:9)\n";
    SW_EXPECT_EQUAL( string( "sw::HitFlashComponent::onTick (HitFlashComponent.cpp:41)" ), string( MaterialChangeHistorySubsystemTestAccess::findCallerLine( stackText ) ) );
    SW_EXPECT_TRUE( MaterialChangeHistorySubsystemTestAccess::findCallerLine( "[Empty CallStack]" ).empty() );
    SW_EXPECT_TRUE( MaterialChangeHistorySubsystemTestAccess::findCallerLine( "  [0] 0x1234 (symbols busy)\n" ).empty() );
}

/**
 * @brief [MaterialChangeHistoryTest] 머티리얼 · 인스턴스의 값과 스위치, 메시의 머티리얼 교체가 앞 값 · 새 값과 함께 엔진 기록부에 온다
 * @details 같은 값을 다시 쓰면 오지 않고, 꺼져 있으면 아무것도 오지 않는다. 변이: 세터 하나가 `ScopedMaterialChange` 를 잃으면 그 세터의 줄이 진다.
 */
SW_TEST_CASE( MaterialChangeHistoryTest, SettersReportPreviousAndNewValue )
{
    using Util                                    = MaterialChangeHistoryTestUtil;
    MaterialChangeHistorySubsystem* const pHistory = engine::EngineScopeUtil::findSubsystem<MaterialChangeHistorySubsystem>();
    SW_REQUIRE_NOT_NULL( pHistory );
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( Util::kMaterial ) );
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );
    const hashed_string          roughness( "_roughness" );
    const hashed_string          detail( "Detail" );

    const ScopedMaterialRecording recording{ *pHistory };
    instance->setScalarParameter( roughness, 0.5f );
    MaterialChangeHistorySubsystem::Record record = Util::takeLatest( *pHistory );
    SW_EXPECT_TRUE( record._type == MaterialChangeType::Parameter );
    SW_EXPECT_EQUAL( string( "Tracked" ), record._ownerName );
    SW_EXPECT_EQUAL( string( "1" ), record._previous ); // 덮기 전에는 부모 값이다
    SW_EXPECT_EQUAL( string( "0.5" ), record._current );
    instance->setScalarParameter( roughness, 0.5f );
    SW_EXPECT_EQUAL( 0u, Util::takeLatest( *pHistory )._count );

    SW_EXPECT_TRUE( instance->setKeywordEnabled( detail, true ) );
    record = Util::takeLatest( *pHistory );
    SW_EXPECT_TRUE( record._type == MaterialChangeType::Permutation );
    SW_EXPECT_EQUAL( string( "off" ), record._previous );
    SW_EXPECT_EQUAL( string( "on" ), record._current );

    SW_EXPECT_TRUE( MaterialTestAccess::setParameter( *material, roughness, "0.25" ) );
    record = Util::takeLatest( *pHistory );
    SW_EXPECT_EQUAL( string( "1" ), record._previous );
    SW_EXPECT_EQUAL( string( "0.25" ), record._current );
    SW_EXPECT_TRUE( material->setStaticSwitch( detail, true ) );
    SW_EXPECT_EQUAL( string( "on" ), Util::takeLatest( *pHistory )._current );

    GameObjectManager    manager;
    MeshComponent* const pMesh = manager.createGameObject( hashed_string( "TrackedWall" ) )->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setMaterial( material.get() );
    SW_EXPECT_EQUAL( 0u, Util::takeLatest( *pHistory )._count ); // 처음 지정한 것은 교체가 아니다
    shared_ptr<Material> other = Material::create();
    SW_REQUIRE_TRUE( other->loadFromDetachedText( Util::kMaterial ) );
    pMesh->setMaterial( other.get() );
    record = Util::takeLatest( *pHistory );
    SW_EXPECT_TRUE( record._type == MaterialChangeType::Material );
    SW_EXPECT_EQUAL( string( "TrackedWall" ), record._ownerName );
    SW_EXPECT_TRUE( record._previous != record._current ); // 이름이 같아도 주소로 갈린다

    pHistory->setRecording( false );
    instance->setScalarParameter( roughness, 0.125f );
    SW_EXPECT_EQUAL( 0u, Util::takeLatest( *pHistory )._count );
}

SW_TEST_FILE_END()
