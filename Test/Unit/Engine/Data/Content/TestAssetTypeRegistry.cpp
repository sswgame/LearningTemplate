#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Unit/Core/Registry/ScopedChainHead.h"
#include "Unit/Engine/Data/Content/AssetTypeRegistryTestAccess.h"

SW_TEST_FILE_BEGIN( TestAssetTypeRegistry )

using namespace sw;

namespace
{
    /** @brief 로더가 불린 횟수를 세는 종류입니다. */
    struct AssetTypeTestAsset
    {
        static inline int32 s_loadCount = 0;

        [[nodiscard]] bool loadFromAsset( const AssetID& assetID )
        {
            ++s_loadCount;
            return assetID.view() == "game/x/data/good.xml";
        }
    };

    struct AssetTypeRegistryTestUtil
    {
        /** @brief 규칙을 그대로 잇는 대표 경로입니다. 규칙이 맞는 가장 짧은 id 입니다. */
        static string makeSampleID( const AssetTypeDesc::PathRule& rule )
        {
            string sample{ rule._prefix };
            sample += rule._contains;
            sample += rule._suffix;
            return sample;
        }
    };
} // namespace

/**
 * @brief [AssetTypeRegistryTest] 경로 규칙은 적은 칸을 모두 보고(대소문자 무시), 규칙이 없으면 어떤 파일에도 맞지 않는지 검증
 */
SW_TEST_CASE( AssetTypeRegistryTest, PathRuleMatchesAllWrittenParts )
{
    const AssetTypeDesc::PathRule rule{ "game/", "/data/", ".xml" };
    SW_EXPECT_TRUE( rule.matches( "game/x/data/items.xml" ) );
    SW_EXPECT_TRUE( rule.matches( "GAME/x/DATA/items.XML" ) );
    SW_EXPECT_FALSE( rule.matches( "common/x/data/items.xml" ) );
    SW_EXPECT_FALSE( rule.matches( "game/x/items.xml" ) );
    SW_EXPECT_FALSE( rule.matches( "game/x/data/items.json" ) );

    const AssetTypeDesc::PathRule noRule{};
    SW_EXPECT_TRUE( noRule.isEmpty() );
    SW_EXPECT_FALSE( noRule.matches( "game/x/data/items.xml" ) );
}

/**
 * @brief [AssetTypeRegistryTest] 등록 줄 하나로 경로 · 이름 찾기가 되고 검사가 진짜 로더를 부르며, 내리면 사라지는지 검증
 */
SW_TEST_CASE( AssetTypeRegistryTest, AutoRegisterCarriesRuleAndLoader )
{
    AssetTypeTestAsset::s_loadCount = 0;
    {
        const AssetTypeAutoRegister autoRegister{ AssetTypeDesc::makeDataFile( "assettypetest", AssetTypeDesc::PathRule{ {}, {}, ".assettypetest.xml" }, AssetTypeLoader::of<AssetTypeTestAsset>( MemoryTag::Game ) ) };

        const AssetTypeDesc* pType = AssetTypeRegistry::findType( "AssetTypeTest" ); // 이름은 대소문자를 가리지 않는다
        SW_REQUIRE_TRUE( pType != nullptr );
        SW_EXPECT_TRUE( pType->_loader._memoryTag == MemoryTag::Game );

        vector<const AssetTypeDesc*> listMatch;
        AssetTypeRegistryTestAccess::collectPathMatches( "game/x/a.assettypetest.xml", listMatch );
        SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listMatch.size() );
        SW_EXPECT_TRUE( listMatch[0] == pType );

        SW_EXPECT_FALSE( AssetTypeRegistry::validateLoad( *pType, AssetID{ "game/x/data/bad.xml" } ) );
        SW_EXPECT_TRUE( AssetTypeRegistry::validateLoad( *pType, AssetID{ "game/x/data/good.xml" } ) );
        SW_EXPECT_EQUAL( 2, AssetTypeTestAsset::s_loadCount );
    }
    SW_EXPECT_TRUE( AssetTypeRegistry::findType( "assettypetest" ) == nullptr );
}

/**
 * @brief [AssetTypeRegistryTest] 접미사로 가르는 종류가 등록 줄에서 접미사를 경로 규칙으로 걸면 카탈로그 편집기가 묻는 판정(`findSingleMatch`)에 나오는지 검증
 * @details 음성 대조: 규칙을 걸지 않은 같은 종류는 접미사로는 찾아도(`findSuffix`) 카탈로그 판정에는 나오지 않는다. 상점 · 전리품 · 날씨 카탈로그가 이 모양으로 편집기 목록에서 빠져 있었다.
 */
SW_TEST_CASE( AssetTypeRegistryTest, SuffixPathRuleListsTheTypeAsACatalog )
{
    static constexpr AssetSuffix kArrSuffix[] = {
        { ".suffixruletest.xml", AssetSuffixRole::Plain }
    };
    AssetTypeDesc def{ "suffixruletest" };
    def._pSuffix     = kArrSuffix;
    def._suffixCount = 1;
    def._loader      = AssetTypeLoader::of<AssetTypeTestAsset>( MemoryTag::Game );
    {
        const AssetTypeAutoRegister autoRegister{ def };
        SW_EXPECT_TRUE( AssetTypeRegistry::findSuffix( "game/x/a.suffixruletest.xml" ).isMatched() );
        SW_EXPECT_NULL( AssetTypeRegistry::findSingleMatch( "game/x/a.suffixruletest.xml" ) );
    }
    const AssetTypeAutoRegister autoRegister{ def.withSuffixPathRule() };
    const AssetTypeDesc*     pType = AssetTypeRegistry::findSingleMatch( "game/x/A.SuffixRuleTest.xml" );
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_TRUE( pType->_name == "suffixruletest" );
    SW_EXPECT_NULL( AssetTypeRegistry::findSingleMatch( "game/x/a.suffixruletest.json" ) );
}

/**
 * @brief [AssetTypeRegistryTest] 점으로 시작하지 않는 접미사는 올리지 않고 문제로 낸다. 받으면 원본 이름 잇기(`AssetCookPath::toSourcePath`)가 마지막 확장자를 찾지 못한다
 */
SW_TEST_CASE( AssetTypeRegistryTest, SuffixWithoutLeadingDotIsRejected )
{
    static constexpr AssetSuffix kArrSuffix[] = {
        { "nodotsuffixtest", AssetSuffixRole::CookSource }
    };
    AssetTypeDesc def{ "nodotsuffixtest" };
    def._pSuffix     = kArrSuffix;
    def._suffixCount = 1;
    {
        const AssetTypeAutoRegister autoRegister{ def };
        SW_EXPECT_TRUE( AssetTypeRegistry::findType( "nodotsuffixtest" ) == nullptr );
        vector<string> listProblem;
        AssetTypeRegistryTestAccess::collectProblems( listProblem );
        SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listProblem.size() );
        SW_EXPECT_TRUE( listProblem[0].find( "must start with '.'" ) != string::npos );
    }
    vector<string> listProblem;
    AssetTypeRegistryTestAccess::collectProblems( listProblem );
    SW_EXPECT_TRUE( listProblem.empty() );
}

/**
 * @brief [AssetTypeRegistryTest] 접미사를 먼저 쥔 종류가 내려가면 그 접미사로 막혔던 종류가 표에 오르고 문제 목록이 빈다
 * @details 음성 대조: 막은 쪽이 내려가도 거절 목록에 두면 종류가 표에 없고(`findType` 단언), 문제 보고가 막은 쪽을 찾지 못해 "asset type has no name" 으로 틀리게 적는다.
 */
SW_TEST_CASE( AssetTypeRegistryTest, RejectedTypeIsPromotedWhenItsBlockerLeaves )
{
    static constexpr AssetSuffix kArrSuffix[] = {
        { ".blockedsuffixtest.xml", AssetSuffixRole::CookSource }
    };
    AssetTypeDesc owner{ "blockedsuffixowner" };
    owner._pSuffix     = kArrSuffix;
    owner._suffixCount = 1;
    AssetTypeDesc blocked{ "blockedsuffixwaiter" };
    blocked._pSuffix     = kArrSuffix;
    blocked._suffixCount = 1;
    {
        unique_ptr<AssetTypeAutoRegister> pOwnerAutoRegister = make_unique<AssetTypeAutoRegister>( owner );
        const AssetTypeAutoRegister     blockedAutoRegister{ blocked };
        SW_EXPECT_TRUE( AssetTypeRegistry::findType( "blockedsuffixwaiter" ) == nullptr );
        vector<string> listProblem;
        AssetTypeRegistryTestAccess::collectProblems( listProblem );
        SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listProblem.size() );
        SW_EXPECT_TRUE( listProblem[0].find( "claimed by two types" ) != string::npos );

        pOwnerAutoRegister.reset();
        SW_EXPECT_TRUE( AssetTypeRegistry::findType( "blockedsuffixwaiter" ) != nullptr );
        listProblem.clear();
        AssetTypeRegistryTestAccess::collectProblems( listProblem );
        SW_EXPECT_TRUE( listProblem.empty() );
    }
    SW_EXPECT_TRUE( AssetTypeRegistry::findType( "blockedsuffixwaiter" ) == nullptr );
}

/**
 * @brief [AssetTypeRegistryTest] 거절된 등록자가 먼저 사라진 뒤 막은 쪽이 내려가면, 남은 거절 등록만 오르고 사라진 등록은 다시 오르지 않는지 검증
 * @details 프로세스 끝의 정적 소멸처럼 거절된 쪽이 먼저 죽는 순서다. 음성 대조: 먼저 죽은 등록을 거절 목록에 두면 막은 쪽이 내려갈 때 그 죽은 정의가 먼저 올라
 *          `findType( "gonesuffixwaiter" )` 가 보이고, 같은 접미사에 막힌 남은 등록은 표에 오르지 못한다.
 */
SW_TEST_CASE( AssetTypeRegistryTest, RejectedAutoRegisterThatLeftFirstIsNotPromoted )
{
    static constexpr AssetSuffix kArrSuffix[] = {
        { ".gonesuffixtest.xml", AssetSuffixRole::CookSource }
    };
    AssetTypeDesc owner{ "gonesuffixowner" };
    owner._pSuffix     = kArrSuffix;
    owner._suffixCount = 1;
    AssetTypeDesc gone{ "gonesuffixwaiter" };
    gone._pSuffix     = kArrSuffix;
    gone._suffixCount = 1;
    AssetTypeDesc stay{ "staysuffixwaiter" };
    stay._pSuffix     = kArrSuffix;
    stay._suffixCount = 1;
    {
        unique_ptr<AssetTypeAutoRegister> pOwnerAutoRegister = make_unique<AssetTypeAutoRegister>( owner );
        unique_ptr<AssetTypeAutoRegister> pGoneAutoRegister  = make_unique<AssetTypeAutoRegister>( gone );
        const AssetTypeAutoRegister       stayAutoRegister{ stay };
        vector<string>                    listProblem;
        AssetTypeRegistryTestAccess::collectProblems( listProblem );
        SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listProblem.size() );

        pGoneAutoRegister.reset();
        pOwnerAutoRegister.reset();
        SW_EXPECT_TRUE( AssetTypeRegistry::findType( "gonesuffixwaiter" ) == nullptr );
        SW_EXPECT_TRUE( AssetTypeRegistry::findType( "staysuffixwaiter" ) != nullptr );
        listProblem.clear();
        AssetTypeRegistryTestAccess::collectProblems( listProblem );
        SW_EXPECT_TRUE( listProblem.empty() );
    }
    SW_EXPECT_TRUE( AssetTypeRegistry::findType( "staysuffixwaiter" ) == nullptr );
}

/**
 * @brief [AssetTypeRegistryTest] 위 사례와 차례를 뒤집어 막은 쪽이 먼저 내려가도, 거절 등록이 하나씩 차례로 오르고 끝에 표에서 모두 빠지는지 검증
 * @details 막은 쪽이 내려가면 먼저 거절된 등록이 오르고, 같은 접미사의 다음 등록은 다시 막힌다. 오른 쪽이 내려가면 남은 등록이 오른다.
 *          음성 대조: 다시 올린 등록을 거절 목록에서 빼지 않으면 문제 보고가 하나 더 나오고, 사본 없이 훑으며 빼면 다음 등록을 건너뛴다.
 */
SW_TEST_CASE( AssetTypeRegistryTest, RejectedAutoRegistersArePromotedInTurnWhenBlockerLeavesFirst )
{
    static constexpr AssetSuffix kArrSuffix[] = {
        { ".turnsuffixtest.xml", AssetSuffixRole::CookSource }
    };
    AssetTypeDesc owner{ "turnsuffixowner" };
    owner._pSuffix     = kArrSuffix;
    owner._suffixCount = 1;
    AssetTypeDesc first{ "turnsuffixfirst" };
    first._pSuffix     = kArrSuffix;
    first._suffixCount = 1;
    AssetTypeDesc second{ "turnsuffixsecond" };
    second._pSuffix     = kArrSuffix;
    second._suffixCount = 1;
    {
        unique_ptr<AssetTypeAutoRegister> pOwnerAutoRegister = make_unique<AssetTypeAutoRegister>( owner );
        unique_ptr<AssetTypeAutoRegister> pFirstAutoRegister = make_unique<AssetTypeAutoRegister>( first );
        const AssetTypeAutoRegister       secondAutoRegister{ second };

        pOwnerAutoRegister.reset();
        SW_EXPECT_TRUE( AssetTypeRegistry::findType( "turnsuffixfirst" ) != nullptr );
        SW_EXPECT_TRUE( AssetTypeRegistry::findType( "turnsuffixsecond" ) == nullptr );
        vector<string> listProblem;
        AssetTypeRegistryTestAccess::collectProblems( listProblem );
        SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listProblem.size() );
        SW_EXPECT_TRUE( listProblem[0].find( "claimed by two types" ) != string::npos );

        pFirstAutoRegister.reset();
        SW_EXPECT_TRUE( AssetTypeRegistry::findType( "turnsuffixsecond" ) != nullptr );
        listProblem.clear();
        AssetTypeRegistryTestAccess::collectProblems( listProblem );
        SW_EXPECT_TRUE( listProblem.empty() );
    }
    SW_EXPECT_TRUE( AssetTypeRegistry::findType( "turnsuffixsecond" ) == nullptr );
}

/**
 * @brief [AssetTypeRegistryTest] 로더 없는 종류의 검사는 실패이고, 올라온 데이터 종류는 모두 로더가 있으며 대표 경로가 자기 한 종류에만 맞는지 검증(한 파일은 정확히 한 종류)
 */
SW_TEST_CASE( AssetTypeRegistryTest, EveryDataTypeHasALoaderAndOwnsItsPaths )
{
    const AssetTypeDesc noLoader{ "noLoader" };
    SW_EXPECT_FALSE( AssetTypeRegistry::validateLoad( noLoader, AssetID{ "game/x.xml" } ) );

    vector<string> listProblem;
    AssetTypeRegistryTestAccess::collectProblems( listProblem );
    SW_EXPECT_TRUE( listProblem.empty() );

    vector<const AssetTypeDesc*> listMatch;
    for ( const AssetTypeDesc* pType : AssetTypeRegistryTestAccess::collectTypes() )
    {
        if ( pType->_pathRule.isEmpty() )
            continue;
        SW_EXPECT_TRUE( pType->_loader._pValidateLoad != nullptr );
        AssetTypeRegistryTestAccess::collectPathMatches( AssetTypeRegistryTestUtil::makeSampleID( pType->_pathRule ), listMatch );
        SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), listMatch.size() );
    }
}

/**
 * @brief [AssetTypeRegistryTest] 모듈 이미지를 올리는 구간에서 만든 등록자는 붙일 때까지 표에 오르지 않아, 리로드하는 새 이미지의 같은 이름이 옛 종류를 건드리지 않는다
 * @details 핫 리로드는 옛 이미지를 언로드하지 않고 미루므로(`DeferredLibraryUnloadQueue`) 옛 등록자의 소멸이 늦다. 모듈 등록이 옛 종류를 뗀 뒤 새 종류를 붙여야 표가 새 로더를 가리킨다.
 *          음성 대조: 만들 때 바로 올리면 새 이미지의 같은 이름이 거절 목록에 남아 문제 보고("registered twice")가 나오고 사슬은 빈다.
 */
SW_TEST_CASE( AssetTypeRegistryTest, AutoRegisterBuiltWhileAModuleImageLoadsWaitsForTheAttach )
{
    struct NoSubsystems final : ISubsystemLocator
    {
        void*                    findInScope( uint64 /*typeHash*/ ) const override { return nullptr; }
        const ISubsystemLocator* getParentScope() const override { return nullptr; }
    };
    const NoSubsystems scope;

    RegistrationChain<ModuleObjectAutoRegister>&           chain = ModuleObjectAutoRegister::getChain();
    const test::ScopedChainHead<ModuleObjectAutoRegister> previousHead{ chain }; // 다른 이미지가 단 것은 끝에 되돌린다
    (void)chain.takeAll();
    const AssetTypeDesc::PathRule rule{ {}, {}, ".reloadtypetest.xml" };
    {
        unique_ptr<AssetTypeAutoRegister> pOldAutoRegister = make_unique<AssetTypeAutoRegister>( AssetTypeDesc::makeDataFile( "reloadtypetest", rule, AssetTypeLoader::of<AssetTypeTestAsset>( MemoryTag::Game ) ) );
        optional<AssetTypeAutoRegister>   newAutoRegister;
        {
            const ScopedModuleLibraryLoad imageLoadScope;
            newAutoRegister.emplace( AssetTypeDesc::makeDataFile( "reloadtypetest", rule, AssetTypeLoader::of<AssetTypeTestAsset>( MemoryTag::EngineMisc ) ) );
        }
        ModuleObjectAutoRegister* const pTaken = chain.takeAll();
        SW_REQUIRE_NOT_NULL( pTaken );
        const AssetTypeDesc* pType = AssetTypeRegistry::findType( "reloadtypetest" );
        SW_REQUIRE_NOT_NULL( pType );
        SW_EXPECT_TRUE( pType->_loader._memoryTag == MemoryTag::Game );
        vector<string> listProblem;
        AssetTypeRegistryTestAccess::collectProblems( listProblem );
        SW_EXPECT_TRUE( listProblem.empty() );

        pOldAutoRegister.reset(); // 옛 이미지의 종류를 뗀다
        SW_EXPECT_NULL( AssetTypeRegistry::findType( "reloadtypetest" ) );
        pTaken->attach( scope ); // 새 이미지의 종류를 붙인다
        pType = AssetTypeRegistry::findType( "reloadtypetest" );
        SW_REQUIRE_NOT_NULL( pType );
        SW_EXPECT_TRUE( pType->_loader._memoryTag == MemoryTag::EngineMisc );
    }
    SW_EXPECT_NULL( AssetTypeRegistry::findType( "reloadtypetest" ) );
}

/**
 * @brief [AssetTypeRegistryTest] 접미사 판정 · 줄기 · 곁 파일 경로가 종류의 접미사 표에서 나오고, 고른 역할의 접미사만 보는지 검증(대소문자 무시, 가장 긴 것)
 * @details 씬처럼 저작본 · 쿠킹본 · 별칭을 가진 종류다. 음성 대조: 역할을 보지 않으면 별칭(`.companiontest`)에서도 곁 경로가 나오고, 가장 긴 것을 고르지 않으면 `a.companiontest.xml` 이 `.xml` 만 뗀다.
 */
SW_TEST_CASE( AssetTypeRegistryTest, SuffixTableGivesStemAndCompanionPath )
{
    static constexpr AssetSuffix kArrSuffix[] = {
        {     ".companiontest.xml", AssetSuffixRole::CookSource},
        {     ".companiontest.bin",     AssetSuffixRole::Cooked},
        {         ".companiontest", AssetSuffixRole::CookedAlias},
    };
    AssetTypeDesc def{ "companiontest" };
    def._pSuffix     = kArrSuffix;
    def._suffixCount = static_cast<uint32>( SW_COUNT_OF( kArrSuffix ) );

    SW_EXPECT_TRUE( def.findCanonicalSourceSuffix() == ".companiontest.xml" );
    SW_EXPECT_TRUE( def.findSuffix( "a/b.companiontest", { AssetSuffixRole::CookSource, AssetSuffixRole::Cooked } ) == nullptr );
    SW_EXPECT_TRUE( def.findSuffix( "a/b.companiontest", { AssetSuffixRole::CookedAlias } ) == &kArrSuffix[2] );
    SW_EXPECT_TRUE( def.findStem( "a/B.CompanionTest.XML", { AssetSuffixRole::CookSource } ) == "a/B" );
    SW_EXPECT_TRUE( def.findStem( "a/b.companiontest.bin", { AssetSuffixRole::CookSource } ).empty() );
    SW_EXPECT_TRUE( def.findStem( "a/b.other.xml", { AssetSuffixRole::CookSource } ).empty() );

    const std::initializer_list<AssetSuffixRole> listFileRole = { AssetSuffixRole::CookSource, AssetSuffixRole::Cooked };
    SW_EXPECT_EQUAL( string( "a/b.navtest" ), def.makeCompanionPath( "a/b.companiontest.xml", listFileRole, ".navtest" ) );
    SW_EXPECT_EQUAL( string( "a/b.navtest" ), def.makeCompanionPath( "a/b.companiontest.bin", listFileRole, ".navtest" ) );
    SW_EXPECT_TRUE( def.makeCompanionPath( "a/b.companiontest", listFileRole, ".navtest" ).empty() );
    SW_EXPECT_TRUE( def.makeCompanionPath( "a/b.prefab.bin", listFileRole, ".navtest" ).empty() );
}

SW_TEST_FILE_END()
