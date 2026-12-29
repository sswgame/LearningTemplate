#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/System/Config/RHIBackend.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/ShaderTestReflection.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestShaderBindingLayout )

// ShaderBindingLayout — 스테이지별 리플렉션을 슬롯으로 합치기(가시성 · CB 멤버 · 구조 버퍼 stride), 이름 조회(선언 이름 · 엔진 구조 버퍼 열거자), 드로우 전 바인딩 계획.
// 리플렉션 값은 손으로 만든다 — 실제 바이트코드의 리플렉션은 ShaderReflectionData 쪽이 본다.

using namespace sw;

namespace
{
    /** @struct ShaderBindingLayoutCacheTestAccess @brief `ShaderBindingLayoutCache` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderBindingLayoutCacheTestAccess
    {
        static constexpr const utf8* kMakeCacheKey = "makeCacheKey";

        static hashed_string makeCacheKey( const RHIPipelineStateDesc& desc, RHIBackend targetFormat ) { return test::ReflectedMethod<hashed_string( const RHIPipelineStateDesc&, RHIBackend )>::callStatic<ShaderBindingLayoutCache>( kMakeCacheKey, desc, targetFormat ); }
    };

    /** @struct ShaderBindingLayoutTestAccess @brief `ShaderBindingLayout` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderBindingLayoutTestAccess
    {
        static constexpr const utf8* kIdentityField = "_identity";

        static const IdentityToken& getIdentity( const ShaderBindingLayout& self ) { return test::ReflectedFieldRead::readReference<IdentityToken>( self, kIdentityField ); }
    };

    struct ShaderBindingLayoutTestUtil
    {
        using StageList = vector<pair<ShaderStage, const ShaderReflectionData*>>;

        /** @brief 라벨 @p pType 의 리소스를 더합니다. 이 파일의 배열 크기 기본값은 1 이다. */
        static void addResource( ShaderReflectionData& reflection, const utf8* pName, const utf8* pType, uint32 space, uint32 bindPoint, uint32 bindCount = 1 )
        {
            test::ShaderTestReflection::addResource( reflection, pName, test::ShaderTestReflection::toType( pType ), space, bindPoint, bindCount );
        }

        static ShaderVariableInfo makeVariable( const utf8* pName, uint32 offset, uint32 size )
        {
            ShaderVariableInfo variable{};
            variable._name   = pName;
            variable._scalar = ShaderScalarType::Float;
            variable._offset = offset;
            variable._size   = size;
            return variable;
        }

        static ShaderBufferInfo& addConstantBuffer( ShaderReflectionData& reflection, const utf8* pName, uint32 bindPoint, uint32 totalSize )
        {
            ShaderBufferInfo buffer{};
            buffer._name      = pName;
            buffer._bindPoint = bindPoint;
            buffer._totalSize = totalSize;
            reflection._listConstantBuffer.push_back( buffer );
            return reflection._listConstantBuffer.back();
        }

        static void addStructuredElement( ShaderReflectionData& reflection, const utf8* pName, uint32 totalSize )
        {
            ShaderBufferInfo element{};
            element._name      = pName;
            element._totalSize = totalSize;
            element._listVariable.push_back( makeVariable( "albedoMap", 0, 4 ) );
            reflection._listStructuredElement.push_back( element );
        }

        static ShaderBindingLayout makeSingleStage( const ShaderReflectionData& reflection )
        {
            StageList listStage;
            listStage.push_back( { ShaderStage::Pixel, &reflection } );
            return ShaderBindingLayout::make( listStage );
        }

        static const ShaderEngineCbPlan::Member* findCbMember( const ShaderBindingLayout& layout, const utf8* pName, EngineConstantBuffer buffer = EngineConstantBuffer::Pass )
        {
            const hashed_string key{ string_view( pName ) };
            for ( const ShaderEngineCbPlan::Member& member : layout.getEngineCbPlan( buffer )._listMember )
            {
                if ( member._valueKey == key )
                    return &member;
            }
            return nullptr;
        }

        static hashed_string name( const utf8* pName ) { return hashed_string{ string_view( pName ) }; }
    };
} // namespace

/**
 * @brief [ShaderBindingLayoutTest] 스테이지가 없거나 리플렉션이 nullptr 이면 빈 레이아웃이다. 모르는 라벨의 리소스는 슬롯이 되지 않는다
 */
SW_TEST_CASE( ShaderBindingLayoutTest, EmptyInputsMakeEmptyLayout )
{
    using Util = ShaderBindingLayoutTestUtil;

    const ShaderBindingLayout noStage = ShaderBindingLayout::make( Util::StageList{} );
    SW_EXPECT_TRUE( noStage.isEmpty() );
    SW_EXPECT_EQUAL( 0u, noStage.getEngineCbPlan( EngineConstantBuffer::Pass )._size );

    const ShaderReflectionData* pNoReflection{ nullptr };
    Util::StageList             listNull;
    listNull.push_back( { ShaderStage::Vertex, pNoReflection } );
    SW_EXPECT_TRUE( ShaderBindingLayout::make( listNull ).isEmpty() );

    ShaderReflectionData reflection;
    Util::addResource( reflection, "g_Strange", "OtherResource", 0, 0 );
    SW_EXPECT_TRUE( Util::makeSingleStage( reflection ).isEmpty() );
}

/**
 * @brief [ShaderBindingLayoutTest] (종류, space, register) 가 같으면 스테이지를 넘어 한 슬롯이다
 */
SW_TEST_CASE( ShaderBindingLayoutTest, SameLocationMergesAcrossStages )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData vertex;
    ShaderReflectionData pixel;
    Util::addResource( vertex, "g_Tex", "Texture", 0, 3 );
    Util::addResource( pixel, "g_Tex", "Texture", 0, 3 );

    Util::StageList listStage;
    listStage.push_back( { ShaderStage::Vertex, &vertex } );
    listStage.push_back( { ShaderStage::Pixel, &pixel } );
    const ShaderBindingLayout layout = ShaderBindingLayout::make( listStage );

    SW_EXPECT_EQUAL( size_t{ 1 }, layout.getSlots().size() );
}

/**
 * @brief [ShaderBindingLayoutTest] 종류 · space · register 중 하나라도 다르면 다른 슬롯이다
 */
SW_TEST_CASE( ShaderBindingLayoutTest, DifferentLocationKeepsSeparateSlots )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData reflection;
    Util::addResource( reflection, "g_A", "Texture", 0, 0 );
    Util::addResource( reflection, "g_B", "Texture", 1, 0 );
    Util::addResource( reflection, "g_C", "Texture", 0, 1 );
    Util::addResource( reflection, "g_D", "Sampler", 0, 0 );

    const ShaderBindingLayout layout = Util::makeSingleStage( reflection );
    SW_REQUIRE_EQUAL( size_t{ 4 }, layout.getSlots().size() );
    const ShaderBindingSlot* pSlot = layout.find( Util::name( "g_B" ) );
    SW_REQUIRE_NOT_NULL( pSlot );
    SW_EXPECT_EQUAL( 1u, pSlot->_space );
    SW_EXPECT_EQUAL( 0u, pSlot->_registerIndex );
    SW_EXPECT_EQUAL( ShaderBindingType::Texture, pSlot->_type );
}

/**
 * @brief [ShaderBindingLayoutTest] 배열 크기는 리소스의 것이지만 상수 버퍼는 언제나 1 이다. 리소스 목록의 CB 는 CB 목록의 슬롯에 합쳐져 멤버를 잃지 않는다
 */
SW_TEST_CASE( ShaderBindingLayoutTest, ArrayCountAndConstantBufferMerge )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData reflection;
    Util::addResource( reflection, "g_Array", "Texture", 0, 4, 8 );
    Util::addResource( reflection, "g_Unbounded", "Texture", 1, 0, 0 );
    Util::addResource( reflection, "PassCB", "ConstantBuffer", 0, 0, 5 );
    Util::addConstantBuffer( reflection, "PassCB", 0, 32 )._listVariable.push_back( Util::makeVariable( "g_Time", 0, 4 ) );

    const ShaderBindingLayout layout = Util::makeSingleStage( reflection );
    SW_REQUIRE_EQUAL( size_t{ 3 }, layout.getSlots().size() );

    const ShaderBindingSlot* pArray = layout.find( Util::name( "g_Array" ) );
    SW_REQUIRE_NOT_NULL( pArray );
    SW_EXPECT_EQUAL( 8u, pArray->_arrayCount );
    const ShaderBindingSlot* pUnbounded = layout.find( Util::name( "g_Unbounded" ) );
    SW_REQUIRE_NOT_NULL( pUnbounded );
    SW_EXPECT_EQUAL( 0u, pUnbounded->_arrayCount );

    const ShaderBindingSlot* pCb = layout.find( Util::name( "PassCB" ) );
    SW_REQUIRE_NOT_NULL( pCb );
    SW_EXPECT_EQUAL( 1u, pCb->_arrayCount );
    SW_EXPECT_EQUAL( 32u, pCb->_cbTotalSize );
    SW_EXPECT_EQUAL( size_t{ 1 }, pCb->_listCbMember.size() );
}

/**
 * @brief [ShaderBindingLayoutTest] CB 멤버 · 크기는 먼저 알린 스테이지의 것이고, 비어 있던 쪽만 뒤 스테이지가 채운다
 */
SW_TEST_CASE( ShaderBindingLayoutTest, ConstantBufferMembersFillOnlyEmpty )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData first;
    ShaderReflectionData second;
    Util::addConstantBuffer( first, "EmptyFirst", 0, 0 );
    Util::addConstantBuffer( second, "EmptyFirst", 0, 48 )._listVariable.push_back( Util::makeVariable( "g_A", 0, 4 ) );
    Util::addConstantBuffer( first, "FullFirst", 1, 16 )._listVariable.push_back( Util::makeVariable( "g_B", 0, 4 ) );
    ShaderBufferInfo& fullSecond = Util::addConstantBuffer( second, "FullFirst", 1, 64 );
    fullSecond._listVariable.push_back( Util::makeVariable( "g_C", 0, 4 ) );
    fullSecond._listVariable.push_back( Util::makeVariable( "g_D", 4, 4 ) );

    Util::StageList listStage;
    listStage.push_back( { ShaderStage::Vertex, &first } );
    listStage.push_back( { ShaderStage::Pixel, &second } );
    const ShaderBindingLayout layout = ShaderBindingLayout::make( listStage );

    const ShaderBindingSlot* pEmptyFirst = layout.find( Util::name( "EmptyFirst" ) );
    SW_REQUIRE_NOT_NULL( pEmptyFirst );
    SW_EXPECT_EQUAL( 48u, pEmptyFirst->_cbTotalSize );
    SW_EXPECT_EQUAL( size_t{ 1 }, pEmptyFirst->_listCbMember.size() );

    const ShaderBindingSlot* pFullFirst = layout.find( Util::name( "FullFirst" ) );
    SW_REQUIRE_NOT_NULL( pFullFirst );
    SW_EXPECT_EQUAL( 16u, pFullFirst->_cbTotalSize );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pFullFirst->_listCbMember.size() );
    SW_EXPECT_TRUE( pFullFirst->_listCbMember[0]._name == "g_B" );
}

/**
 * @brief [ShaderBindingLayoutTest] 구조 버퍼 stride 는 다른 스테이지의 원소에서도 이름으로 붙는다(RW 포함). 크기 0 · 다른 이름 · 구조 버퍼가 아닌 슬롯은 붙지 않고, 먼저 붙은 값이 남는다
 */
SW_TEST_CASE( ShaderBindingLayoutTest, StructuredStrideAttachesByName )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData vertex;
    Util::addResource( vertex, "g_Read", "StructuredBuffer", 0, 4 );
    Util::addResource( vertex, "g_Write", "UAV", 0, 0 );
    Util::addResource( vertex, "g_Zero", "StructuredBuffer", 0, 5 );
    Util::addResource( vertex, "g_NotBuffer", "Texture", 0, 6 );

    ShaderReflectionData pixel;
    Util::addStructuredElement( pixel, "g_Read", 48 );
    Util::addStructuredElement( pixel, "g_Read", 96 );
    Util::addStructuredElement( pixel, "g_Write", 16 );
    Util::addStructuredElement( pixel, "g_Zero", 0 );
    Util::addStructuredElement( pixel, "g_NotBuffer", 32 );
    Util::addStructuredElement( pixel, "g_Other", 32 );

    Util::StageList listStage;
    listStage.push_back( { ShaderStage::Vertex, &vertex } );
    listStage.push_back( { ShaderStage::Pixel, &pixel } );
    const ShaderBindingLayout layout = ShaderBindingLayout::make( listStage );

    const ShaderBindingSlot* pRead = layout.find( Util::name( "g_Read" ) );
    SW_REQUIRE_NOT_NULL( pRead );
    SW_EXPECT_EQUAL( 48u, pRead->_elementStride );
    SW_EXPECT_EQUAL( size_t{ 1 }, pRead->_listElementMember.size() );

    const ShaderBindingSlot* pWrite = layout.find( Util::name( "g_Write" ) );
    SW_REQUIRE_NOT_NULL( pWrite );
    SW_EXPECT_EQUAL( 16u, pWrite->_elementStride );

    const ShaderBindingSlot* pZero = layout.find( Util::name( "g_Zero" ) );
    SW_REQUIRE_NOT_NULL( pZero );
    SW_EXPECT_EQUAL( 0u, pZero->_elementStride );
    SW_EXPECT_TRUE( pZero->_listElementMember.empty() );

    const ShaderBindingSlot* pNotBuffer = layout.find( Util::name( "g_NotBuffer" ) );
    SW_REQUIRE_NOT_NULL( pNotBuffer );
    SW_EXPECT_EQUAL( 0u, pNotBuffer->_elementStride );

    SW_EXPECT_TRUE( layout.find( Util::name( "g_Other" ) ) == nullptr );
}

/**
 * @brief [ShaderBindingLayoutTest] 이름 찾기는 선언 이름 그대로이고, 엔진 구조 버퍼는 선언 표(`shaderslot::kArrEngineStructuredBufferName`)와 똑같은 선언만 열거자로 찾는다
 * @details 변이: 선언 이름에서 `g_` 를 떼어 별칭을 두면 `SwMaterials` · `FooIndex` 이름 찾기가 슬롯을 돌려주고, 이름 끝 · 앞으로 가르면 `SwInstances`(앞말 없는 선언)가 엔진 버퍼가 된다.
 */
SW_TEST_CASE( ShaderBindingLayoutTest, FindByDeclaredNameAndEngineBuffer )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData reflection;
    Util::addResource( reflection, "g_SwMaterials", "StructuredBuffer", 0, 5 );
    Util::addResource( reflection, "SwInstances", "StructuredBuffer", 0, 4 );
    Util::addResource( reflection, "ShadowMap", "Texture", 0, 1 );
    Util::addResource( reflection, "g_FooIndex", "Texture", 0, 2 );
    Util::addResource( reflection, "g_", "Texture", 0, 3 );

    const ShaderBindingLayout layout = Util::makeSingleStage( reflection );

    const ShaderBindingSlot* pDeclared = layout.find( Util::name( "g_SwMaterials" ) );
    SW_REQUIRE_NOT_NULL( pDeclared );
    SW_EXPECT_TRUE( layout.find( EngineStructuredBuffer::Materials ) == pDeclared );
    SW_EXPECT_TRUE( layout.find( Util::name( "SwMaterials" ) ) == nullptr );
    SW_EXPECT_TRUE( layout.find( EngineStructuredBuffer::Instances ) == nullptr );
    SW_EXPECT_TRUE( layout.find( Util::name( "SwInstances" ) ) != nullptr );

    SW_EXPECT_TRUE( layout.find( Util::name( "ShadowMap" ) ) != nullptr );
    SW_EXPECT_TRUE( layout.find( Util::name( "FooIndex" ) ) == nullptr );
    SW_EXPECT_TRUE( layout.find( Util::name( "g_FooIndex" ) ) != nullptr );
    SW_EXPECT_TRUE( layout.find( Util::name( "g_" ) ) != nullptr );
    SW_EXPECT_TRUE( layout.find( Util::name( "NoSuchBinding" ) ) == nullptr );

    const ShaderBindingLayout empty{};
    SW_EXPECT_TRUE( empty.find( EngineStructuredBuffer::Materials ) == nullptr );
}

/**
 * @brief [ShaderBindingLayoutTest] 같은 이름이 두 자리에 있으면 조회는 먼저 것을 찾는다. 엔진 구조 버퍼 찾기도 같은 슬롯이다
 */
SW_TEST_CASE( ShaderBindingLayoutTest, DuplicateNamesKeepFirstSlot )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData reflection;
    Util::addResource( reflection, "g_Dup", "Texture", 0, 1 );
    Util::addResource( reflection, "g_Dup", "Texture", 0, 2 );
    Util::addResource( reflection, "Plain", "Texture", 0, 3 );
    Util::addResource( reflection, "g_Plain", "Texture", 0, 4 );
    Util::addResource( reflection, "g_SwLights", "StructuredBuffer", 0, 8 );
    Util::addResource( reflection, "g_SwLights", "StructuredBuffer", 0, 9 );

    const ShaderBindingLayout layout = Util::makeSingleStage( reflection );
    SW_EXPECT_EQUAL( size_t{ 6 }, layout.getSlots().size() );

    const ShaderBindingSlot* pLights = layout.find( EngineStructuredBuffer::Lights );
    SW_REQUIRE_NOT_NULL( pLights );
    SW_EXPECT_EQUAL( 8u, pLights->_registerIndex );

    const ShaderBindingSlot* pDup = layout.find( Util::name( "g_Dup" ) );
    SW_REQUIRE_NOT_NULL( pDup );
    SW_EXPECT_EQUAL( 1u, pDup->_registerIndex );

    const ShaderBindingSlot* pPlain = layout.find( Util::name( "Plain" ) );
    SW_REQUIRE_NOT_NULL( pPlain );
    SW_EXPECT_EQUAL( 3u, pPlain->_registerIndex );
    const ShaderBindingSlot* pGlobalPlain = layout.find( Util::name( "g_Plain" ) );
    SW_REQUIRE_NOT_NULL( pGlobalPlain );
    SW_EXPECT_EQUAL( 4u, pGlobalPlain->_registerIndex );
}

/**
 * @brief [ShaderBindingLayoutTest] 엔진 CB 크기: 머티리얼 CB · 엔진 버퍼가 아닌 CB 는 빠지고, 선언 크기와 멤버 끝 중 큰 값이다
 */
SW_TEST_CASE( ShaderBindingLayoutTest, EngineCbSizeSkipsMaterialAndTakesMaximum )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData reflection;
    Util::addConstantBuffer( reflection, shaderslot::cbname::kMaterial, 1, 1024 )._listVariable.push_back( Util::makeVariable( "g_MaterialValue", 0, 4 ) );
    Util::addConstantBuffer( reflection, shaderslot::cbname::kPass, 0, 16 )._listVariable.push_back( Util::makeVariable( "g_Past", 32, 16 ) ); // 크기(16)보다 멤버 끝(48)이 크다

    const ShaderBindingLayout layout = Util::makeSingleStage( reflection );
    SW_EXPECT_EQUAL( 48u, layout.getEngineCbPlan( EngineConstantBuffer::Pass )._size );
    SW_EXPECT_TRUE( Util::findCbMember( layout, "g_MaterialValue" ) == nullptr );

    const ShaderEngineCbPlan::Member* pPast = Util::findCbMember( layout, "g_Past" );
    SW_REQUIRE_NOT_NULL( pPast );
    SW_EXPECT_EQUAL( 32u, pPast->_offset );
    SW_EXPECT_EQUAL( 16u, pPast->_size );

    ShaderReflectionData sizeWins;
    Util::addConstantBuffer( sizeWins, shaderslot::cbname::kPass, 0, 256 )._listVariable.push_back( Util::makeVariable( "g_Time", 0, 4 ) );
    Util::addConstantBuffer( sizeWins, "Other", 2, 64 )._listVariable.push_back( Util::makeVariable( "g_Other", 0, 4 ) );
    const ShaderBindingLayout sizeLayout = Util::makeSingleStage( sizeWins );
    SW_EXPECT_EQUAL( 256u, sizeLayout.getEngineCbPlan( EngineConstantBuffer::Pass )._size );
    SW_EXPECT_TRUE( Util::findCbMember( sizeLayout, "g_Other" ) == nullptr ); // 엔진 버퍼가 아닌 cbuffer(컴퓨트 매개변수 · 루트 상수 에뮬)는 채우지 않는다
}

/**
 * @brief [ShaderBindingLayoutTest] 칸은 선언한 cbuffer(PassCB · ViewCB · FrameCB)의 계획에만 들고, 오프셋은 그 버퍼 안의 것이다. 읽지 않는 버퍼의 계획은 비어 있다
 */
SW_TEST_CASE( ShaderBindingLayoutTest, EngineCbPlansFollowTheDeclaringBuffer )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData reflection;
    Util::addConstantBuffer( reflection, shaderslot::cbname::kView, shaderslot::kViewConstantBuffer, 64 )._listVariable.push_back( Util::makeVariable( "g_ViewProj", 0, 64 ) );
    Util::addConstantBuffer( reflection, shaderslot::cbname::kPass, shaderslot::kPassConstantBuffer, 16 )._listVariable.push_back( Util::makeVariable( "g_Flags", 0, 4 ) );

    const ShaderBindingLayout layout = Util::makeSingleStage( reflection );
    SW_EXPECT_TRUE( Util::findCbMember( layout, "g_ViewProj", EngineConstantBuffer::View ) != nullptr );
    SW_EXPECT_TRUE( Util::findCbMember( layout, "g_ViewProj", EngineConstantBuffer::Pass ) == nullptr );
    SW_EXPECT_TRUE( Util::findCbMember( layout, "g_Flags", EngineConstantBuffer::Pass ) != nullptr );
    SW_EXPECT_EQUAL( 64u, layout.getEngineCbPlan( EngineConstantBuffer::View )._size );
    SW_EXPECT_EQUAL( 16u, layout.getEngineCbPlan( EngineConstantBuffer::Pass )._size );
    SW_EXPECT_TRUE( layout.getEngineCbPlan( EngineConstantBuffer::Frame ).isEmpty() );
    // 같은 배치는 같은 해시다 — 뷰의 패스들이 ViewCB 슬롯 하나를 나눠 쓴다(EngineConstantRing 의 뷰 표 키).
    SW_EXPECT_EQUAL( layout.getEngineCbPlan( EngineConstantBuffer::View )._layoutHash, Util::makeSingleStage( reflection ).getEngineCbPlan( EngineConstantBuffer::View )._layoutHash );
    SW_EXPECT_TRUE( layout.getEngineCbPlan( EngineConstantBuffer::View )._layoutHash != layout.getEngineCbPlan( EngineConstantBuffer::Pass )._layoutHash );
}

/**
 * @brief [ShaderBindingLayoutTest] 자동 번호 키: 번호 칸 선언(shaderslot::BindlessIndexField::tryParse)에 있는 엔진 텍스처 · 구조 버퍼 칸만이고, 칸은 그 선언의 열거자(역할 · 구조 버퍼)를 든다
 * @details 이름이 Index 로 끝나도 선언에 없으면 대상이 아니다(`g_FooIndex` · `g_Index` · `g_WideIndex`). 변이: 접미사로 가르면 그 셋이 키를 받아 단언이 진다.
 */
SW_TEST_CASE( ShaderBindingLayoutTest, AutoIndexKeyRules )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData reflection;
    ShaderBufferInfo&    cb = Util::addConstantBuffer( reflection, "PassCB", 0, 64 );
    cb._listVariable.push_back( Util::makeVariable( "g_ShadowMapIndex", 0, 4 ) );
    cb._listVariable.push_back( Util::makeVariable( "g_IndexCount", 4, 4 ) );
    cb._listVariable.push_back( Util::makeVariable( "g_Index", 8, 4 ) );
    cb._listVariable.push_back( Util::makeVariable( "g_FirstIndexOffset", 12, 4 ) );
    cb._listVariable.push_back( Util::makeVariable( "g_WideIndex", 16, 8 ) );
    cb._listVariable.push_back( Util::makeVariable( "g_Time", 24, 4 ) );
    cb._listVariable.push_back( Util::makeVariable( "g_SwPreviousInstanceWorldsIndex", 28, 4 ) );
    cb._listVariable.push_back( Util::makeVariable( "g_FooIndex", 32, 4 ) );

    const ShaderBindingLayout layout     = Util::makeSingleStage( reflection );
    const auto                findMember = [&layout]( const utf8* pField )
    { return Util::findCbMember( layout, pField ); };
    const auto expectTexture = [&findMember]( const utf8* pField, EngineTextureRole role )
    {
        const ShaderEngineCbPlan::Member* pMember = findMember( pField );
        SW_REQUIRE_NOT_NULL( pMember );
        SW_REQUIRE_TRUE( pMember->_autoIndexTexture.has_value() );
        SW_EXPECT_TRUE( *pMember->_autoIndexTexture == role );
        SW_EXPECT_FALSE( pMember->_autoIndexBuffer.has_value() );
    };
    const auto expectBuffer = [&findMember]( const utf8* pField, EngineStructuredBuffer buffer )
    {
        const ShaderEngineCbPlan::Member* pMember = findMember( pField );
        SW_REQUIRE_NOT_NULL( pMember );
        SW_REQUIRE_TRUE( pMember->_autoIndexBuffer.has_value() );
        SW_EXPECT_TRUE( *pMember->_autoIndexBuffer == buffer );
        SW_EXPECT_FALSE( pMember->_autoIndexTexture.has_value() );
    };
    const auto expectNone = [&findMember]( const utf8* pField )
    {
        const ShaderEngineCbPlan::Member* pMember = findMember( pField );
        SW_REQUIRE_NOT_NULL( pMember );
        SW_EXPECT_FALSE( pMember->isAutoIndex() );
    };

    expectTexture( "g_ShadowMapIndex", EngineTextureRole::ShadowMap );
    expectBuffer( "g_SwPreviousInstanceWorldsIndex", EngineStructuredBuffer::PreviousInstanceWorlds ); // 구조 버퍼의 칸 — 레지스트리는 열거자로 찾는다
    expectNone( "g_IndexCount" );
    expectNone( "g_FirstIndexOffset" );
    expectNone( "g_Index" );
    expectNone( "g_WideIndex" );
    expectNone( "g_FooIndex" ); // 엔진 텍스처 · 구조 버퍼가 아닌 이름
    expectNone( "g_Time" );
}

/**
 * @brief [ShaderBindingLayoutTest] 리소스 바인딩 계획: 선언 표에 있는 엔진 구조 버퍼만 그 열거자(`ShaderBindingLayout::ResourceBindOp::_buffer`)로 들어간다
 * @details 표 밖 구조 버퍼(컴퓨트 매개변수 `g_Particles`) · 텍스처 · RW · 샘플러 · CB 는 레지스트리에 등록하는 쪽이 없어 빠진다. 변이: 구조 버퍼 선언을 모두 받으면 `g_Particles` 가 든다. 진단 이름은 선언 이름 그대로다.
 */
SW_TEST_CASE( ShaderBindingLayoutTest, ResourceBindOpsCoverEngineStructuredBuffers )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData reflection;
    Util::addResource( reflection, "g_SwMaterials", "StructuredBuffer", 0, 5 );
    Util::addResource( reflection, "g_SwPreviousInstanceWorlds", "StructuredBuffer", 0, 15 );
    Util::addResource( reflection, "g_Particles", "StructuredBuffer", 0, 6 );
    Util::addResource( reflection, "ShadowMap", "Texture", 0, 7 );
    Util::addResource( reflection, "g_Write", "UAV", 0, 0 );
    Util::addResource( reflection, "g_RwImage", "RWTexture", 0, 1 );
    Util::addResource( reflection, "g_Sampler", "Sampler", 0, 0 );
    Util::addResource( reflection, "PassCB", "ConstantBuffer", 0, 0 );

    const ShaderBindingLayout                          layout = Util::makeSingleStage( reflection );
    const vector<ShaderBindingLayout::ResourceBindOp>& listOp = layout.getResourceBindOps();
    SW_REQUIRE_EQUAL( size_t{ 2 }, listOp.size() );

    SW_EXPECT_TRUE( listOp[0]._buffer == EngineStructuredBuffer::Materials );
    SW_EXPECT_TRUE( listOp[0]._lookupKey == Util::name( "g_SwMaterials" ) );
    SW_EXPECT_EQUAL( 5u, listOp[0]._registerIndex );

    SW_EXPECT_TRUE( listOp[1]._buffer == EngineStructuredBuffer::PreviousInstanceWorlds );
    SW_EXPECT_TRUE( listOp[1]._lookupKey == Util::name( "g_SwPreviousInstanceWorlds" ) );
    SW_EXPECT_EQUAL( 15u, listOp[1]._registerIndex );
    SW_EXPECT_TRUE( layout.usesMaterialData() );
}

/**
 * @brief [ShaderBindingLayoutTest] 같은 자리에 다시 지은 레이아웃(핫 리로드가 캐시 항목을 새로 채운 것)은 정체성이 달라 레이아웃 키 표에서 옛 값을 집지 않는다
 * @details 변이: 표의 키가 주소(`const ShaderBindingLayout*`)면 다시 지은 레이아웃이 옛 값에 적중해 마지막 단언이 진다.
 */
SW_TEST_CASE( ShaderBindingLayoutTest, RebuiltLayoutAtSameAddressIsNewIdentity )
{
    using Util                                    = ShaderBindingLayoutTestUtil;
    ShaderBindingLayout                  layout   = ShaderBindingLayout::make( Util::StageList{} );
    const ShaderBindingLayout* const     pAddress = &layout;
    unordered_map<IdentityToken, uint32> mapByLayout;
    mapByLayout.emplace( ShaderBindingLayoutTestAccess::getIdentity( layout ), 7u );

    const ShaderBindingLayout copy = layout; // 사본은 같은 내용이라 정체성을 나눠 든다
    SW_EXPECT_TRUE( ShaderBindingLayoutTestAccess::getIdentity( copy ) == ShaderBindingLayoutTestAccess::getIdentity( layout ) );

    layout = ShaderBindingLayout::make( Util::StageList{} );
    SW_REQUIRE_TRUE( &layout == pAddress ); // 같은 주소
    SW_EXPECT_TRUE( ShaderBindingLayoutTestAccess::getIdentity( layout ).isValid() );
    SW_EXPECT_FALSE( ContainerUtil::contains( mapByLayout, ShaderBindingLayoutTestAccess::getIdentity( layout ) ) );
}

/**
 * @brief [ShaderBindingLayoutTest] 레이아웃 캐시 키는 define 경계 · 진입점을 잃지 않는다 — 값 `1|B=1` 하나와 define 둘, 같은 파일의 다른 진입점은 다른 키다
 * @details 변이: 구분자를 `|` 로 되돌리면 첫 단언이, 진입점을 키에서 빼면 둘째 단언이 진다.
 */
SW_TEST_CASE( ShaderBindingLayoutTest, CacheKeyKeepsDefineBoundariesAndEntryPoints )
{
    RHIPipelineStateDesc base;
    base._vertexShaderPath      = "engine/shaders/surface/forward_lit.hlsl";
    base._pixelShaderPath       = "engine/shaders/surface/forward_lit.hlsl";
    RHIPipelineStateDesc joined = base;
    RHIPipelineStateDesc split  = base;
    RHIPipelineStateDesc other  = base;
    joined._listShaderDefine    = { "A=1|B=1" };
    split._listShaderDefine     = { "A=1", "B=1" };
    other._pixelEntryPoint      = "PSOther";
    SW_EXPECT_TRUE( ShaderBindingLayoutCacheTestAccess::makeCacheKey( joined, RHIBackend::Vulkan ) != ShaderBindingLayoutCacheTestAccess::makeCacheKey( split, RHIBackend::Vulkan ) );
    SW_EXPECT_TRUE( ShaderBindingLayoutCacheTestAccess::makeCacheKey( other, RHIBackend::Vulkan ) != ShaderBindingLayoutCacheTestAccess::makeCacheKey( base, RHIBackend::Vulkan ) );
}

/**
 * @brief [ShaderBindingLayoutTest] 키가 빌더의 스택 용량(512 바이트)을 넘어도 끝의 define 까지 키에 든다
 * @details 변이: 키를 고정 용량에서 자르면 경로가 긴 두 변형이 define 만 달라도 같은 레이아웃을 받아 단언이 진다.
 */
SW_TEST_CASE( ShaderBindingLayoutTest, CacheKeyKeepsDefinesPastBuilderCapacity )
{
    string longPath( 400, 'a' );
    longPath += ".hlsl";
    RHIPipelineStateDesc first;
    first._vertexShaderPath     = longPath;
    first._pixelShaderPath      = longPath;
    RHIPipelineStateDesc second = first;
    first._listShaderDefine     = { "VARIANT=1" };
    second._listShaderDefine    = { "VARIANT=2" };
    SW_EXPECT_TRUE( ShaderBindingLayoutCacheTestAccess::makeCacheKey( first, RHIBackend::Vulkan ) != ShaderBindingLayoutCacheTestAccess::makeCacheKey( second, RHIBackend::Vulkan ) );
}

/**
 * @brief [ShaderBindingLayoutTest] 비운 캐시가 앞서 내준 레이아웃 참조는 캐시 수명 동안 살아 있다(병렬 기록 스레드가 쥔 참조)
 * @details 변이: `clear` · `invalidateByShaderPath` 가 항목을 바로 해제하면 ASan 이 첫 참조 읽기에서 해제 후 사용을 잡는다.
 */
SW_TEST_CASE( ShaderBindingLayoutTest, ClearedCacheKeepsHandedOutLayouts )
{
    ShaderBindingLayoutCache   cache;
    const RHIPipelineStateDesc desc{};
    const ShaderBindingLayout& before   = cache.getOrCreate( desc, RHIBackend::Vulkan, RHICapabilities{} );
    const IdentityToken        identity = ShaderBindingLayoutTestAccess::getIdentity( before );
    cache.clear();
    SW_EXPECT_TRUE( before.isEmpty() );
    SW_EXPECT_TRUE( ShaderBindingLayoutTestAccess::getIdentity( before ) == identity );
    const ShaderBindingLayout& after = cache.getOrCreate( desc, RHIBackend::Vulkan, RHICapabilities{} );
    SW_EXPECT_TRUE( &after != &before );
    SW_EXPECT_TRUE( ShaderBindingLayoutTestAccess::getIdentity( after ) != identity );
}

/**
 * @brief [ShaderBindingLayoutTest] 머티리얼 데이터 · 텍스처 · 머티리얼 CB 를 하나라도 거는 셰이더만 머티리얼을 읽는다(깊이 셰이더는 아니다)
 * @details 변이: 텍스처나 머티리얼 CB 를 세지 않으면 그 단언이 진다.
 */
SW_TEST_CASE( ShaderBindingLayoutTest, UsesMaterialDataOnlyWhenBound )
{
    using Util = ShaderBindingLayoutTestUtil;
    ShaderReflectionData depth{};
    Util::addConstantBuffer( depth, shaderslot::cbname::kPass, shaderslot::kPassConstantBuffer, 64 );
    Util::addResource( depth, shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Instances], "StructuredBuffer", 0, 4 );
    SW_EXPECT_FALSE( Util::makeSingleStage( depth ).usesMaterialData() );

    ShaderReflectionData materials = depth;
    Util::addResource( materials, shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Materials], "StructuredBuffer", 0, 5 );
    SW_EXPECT_TRUE( Util::makeSingleStage( materials ).usesMaterialData() );
    SW_EXPECT_FALSE( Util::makeSingleStage( materials ).usesMaterialCb() );

    ShaderReflectionData texture = depth;
    Util::addResource( texture, "g_AnyTexture", "Texture", 0, 16 );
    SW_EXPECT_TRUE( Util::makeSingleStage( texture ).usesMaterialData() );

    ShaderReflectionData materialCb = depth;
    Util::addConstantBuffer( materialCb, shaderslot::cbname::kMaterial, shaderslot::kMaterialConstantBuffer, 64 );
    SW_EXPECT_TRUE( Util::makeSingleStage( materialCb ).usesMaterialData() );
    SW_EXPECT_TRUE( Util::makeSingleStage( materialCb ).usesMaterialCb() );
}

/**
 * @brief [ShaderBindingLayoutTest] 머티리얼 데이터는 읽는 쪽의 선언이 싼 쪽과 같을 때만 읽을 수 있다 — 크기 · 멤버 자리 · 형식이 다르거나 싼 쪽에 그 버퍼가 없으면 못 읽고, 읽지 않는 셰이더는 언제나 된다
 * @details 변이: 크기만 견주면 같은 크기에서 멤버 차례를 바꾼 단언이, 이름 · 자리만 견주면 수 종류를 바꾼 단언이 진다. 머티리얼 CB 를 빼면 마지막 단언이 진다.
 */
SW_TEST_CASE( ShaderBindingLayoutTest, ReadsMaterialDataOnlyWithTheSameStruct )
{
    using Util                   = ShaderBindingLayoutTestUtil;
    const utf8* const pMaterials = shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Materials];
    const auto        makeLayout = [pMaterials]( uint32 totalSize, const vector<ShaderVariableInfo>& listMember )
    {
        ShaderReflectionData reflection;
        Util::addResource( reflection, pMaterials, "StructuredBuffer", 0, 5 );
        ShaderBufferInfo element{};
        element._name         = pMaterials;
        element._totalSize    = totalSize;
        element._listVariable = listMember;
        reflection._listStructuredElement.push_back( element );
        return Util::makeSingleStage( reflection );
    };
    const vector<ShaderVariableInfo> listMember{ Util::makeVariable( "_roughness", 0, 4 ), Util::makeVariable( "_metallic", 4, 4 ) };
    vector<ShaderVariableInfo>       listOtherType = listMember;
    listOtherType[1]._scalar                       = ShaderScalarType::Uint;
    vector<ShaderVariableInfo> listUsed            = listMember;
    listUsed[0]._usage                             = ShaderVariableUsage::Used;

    const ShaderBindingLayout previous = makeLayout( 16, listMember );
    SW_EXPECT_TRUE( previous.canReadMaterialDataPackedFor( makeLayout( 16, listMember ) ) );
    SW_EXPECT_TRUE( previous.canReadMaterialDataPackedFor( makeLayout( 16, listUsed ) ) ); // 읽는지는 바이트 배치와 무관하다
    SW_EXPECT_FALSE( previous.canReadMaterialDataPackedFor( makeLayout( 32, listMember ) ) );
    SW_EXPECT_FALSE( previous.canReadMaterialDataPackedFor( makeLayout( 16, { Util::makeVariable( "_metallic", 0, 4 ), Util::makeVariable( "_roughness", 4, 4 ) } ) ) );
    SW_EXPECT_FALSE( previous.canReadMaterialDataPackedFor( makeLayout( 16, listOtherType ) ) );

    const ShaderBindingLayout noMaterial = Util::makeSingleStage( ShaderReflectionData{} );
    SW_EXPECT_FALSE( previous.canReadMaterialDataPackedFor( noMaterial ) );
    SW_EXPECT_TRUE( noMaterial.canReadMaterialDataPackedFor( previous ) );

    ShaderReflectionData smallCb;
    ShaderReflectionData largeCb;
    Util::addConstantBuffer( smallCb, shaderslot::cbname::kMaterial, shaderslot::kMaterialConstantBuffer, 64 );
    Util::addConstantBuffer( largeCb, shaderslot::cbname::kMaterial, shaderslot::kMaterialConstantBuffer, 80 );
    SW_EXPECT_FALSE( Util::makeSingleStage( smallCb ).canReadMaterialDataPackedFor( Util::makeSingleStage( largeCb ) ) );
}

SW_TEST_FILE_END()
