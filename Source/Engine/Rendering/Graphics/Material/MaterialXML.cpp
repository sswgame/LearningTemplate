#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialXML.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Material/RenderBlendPreset.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 머티리얼 XML 의 반복 구조(문자열 목록 · 프로퍼티 줄)를 쓰는 TU 로컬 도우미입니다. 읽기는 칸 읽기 하나다(`MaterialRootParams`). */
        struct MaterialXMLInternal
        {
            /** @brief 글 목록을 칸 @p listValue(@p def 의 멤버) 이름의 자식 원소로 씁니다. 빈 목록은 쓰지 않는다. */
            template <typename TDef>
            static void appendStringListItems( XMLNode parent, const TDef& def, const vector<string>& listValue )
            {
                if ( listValue.empty() )
                    return;
                const XMLNode list = XMLFields::appendFieldChild( parent, def, listValue );
                for ( const string& valueString : listValue )
                {
                    list.appendChild( kXMLItemTag ).setValue( valueString );
                }
            }

            /**
             * @brief 프로퍼티 하나를 파일 칸으로 옮깁니다. 종류가 읽지 않는 칸은 기본값으로 둔다.
             * @param outOmitted 이 값과 같은 칸은 쓰지 않는다(`XMLFields::writeProperties` 의 기본값 자리). 종류가 읽는 범위 · 색 칸은 다른 값을 넣어 기본값이어도 쓰게 한다 —
             *                   적지 않은 칸을 부모 값으로 읽는 차이 저장(`DataInheritance::makeDelta`)이 자식의 기본값을 잃지 않게.
             */
            [[nodiscard]] static MaterialPropertyParams makePropertyParams( const MaterialProperty& prop, MaterialPropertyParams& outOmitted )
            {
                MaterialPropertyParams params;
                params._name         = prop._name;
                params._type         = MaterialPacking::typeToString( prop._type );
                params._defaultValue = prop._defaultValue;
                if ( prop._value != prop._defaultValue )
                    params._value = prop._value;
                params._assetPath     = prop._assetPath;
                params._enumType      = prop._enumType;
                params._displayName   = prop._displayName;
                params._group         = prop._group;
                params._tooltip       = prop._tooltip;
                params._shaderKeyword = prop._shaderKeyword;
                params._collection    = prop._collectionPath;
                if ( prop._collectionPath.empty() == false )
                    params._collectionParameter = prop._collectionParameter;
                params._bHidden   = prop._bHidden;
                params._bAdvanced = prop._bAdvanced;

                outOmitted = MaterialPropertyParams{};
                if ( prop._type == MaterialPropertyType::Range )
                {
                    params._min     = prop._min;
                    params._max     = prop._max;
                    outOmitted._min = prop._min == 0.0f ? 1.0f : 0.0f;
                    outOmitted._max = prop._max == 0.0f ? 1.0f : 0.0f;
                }
                if ( prop._type == MaterialPropertyType::Color )
                {
                    params._bHdr     = prop._bHDR;
                    outOmitted._bHdr = prop._bHDR != SW_FALSE ? SW_FALSE : SW_TRUE;
                }
                if ( prop._type == MaterialPropertyType::Color || MaterialPacking::isTextureType( prop._type ) )
                {
                    params._bSrgb     = prop._bSRGB;
                    outOmitted._bSrgb = prop._bSRGB != SW_FALSE ? SW_FALSE : SW_TRUE;
                }
                return params;
            }
        };
    } // namespace

    MaterialPropertyParams::MaterialPropertyParams()
        : _bHdr{ SW_FALSE }
        , _bSrgb{ SW_TRUE }
        , _bHidden{ SW_FALSE }
        , _bAdvanced{ SW_FALSE }
    {
    }

    void MaterialXML::writeName( XMLNode root, string_view name )
    {
        const MaterialRootParams rootShape{};
        XMLFields::writeFieldText( root, rootShape, rootShape._name, name );
    }

    bool MaterialXML::parsePropertyNode( XMLNode item, MaterialProperty& outProp )
    {
        // 칸은 스키마(`MaterialPropertyParams`)가 정한다 — 철자가 다른 속성(bSRGB · bHDR 처럼)이 조용히 기본값이 되지 않게 모르는 이름은 로드 오류다.
        // 읽지 못한 칸의 오류는 줄의 이름표(`<item name="…">`)가 어느 프로퍼티인지 적는다.
        auto [params, bParamsRead] = XMLFields::readPropertiesAndReport<MaterialPropertyParams>( item, "MaterialProperty" );
        if ( bParamsRead == false )
            return false;
        optional<MaterialProperty> prop = makeProperty( params );
        if ( prop.has_value() == false )
            return false;
        outProp = std::move( *prop );
        return true;
    }

    optional<MaterialProperty> MaterialXML::makeProperty( const MaterialPropertyParams& params )
    {
        MaterialProperty prop{};
        prop._name = params._name;
        uint32 size{ 0 };
        if ( params._type.empty() == false )
            prop._type = MaterialPacking::stringToType( params._type, size );
        // 기본값과 현재 값은 한쪽만 적으면 다른 쪽이 따라간다.
        prop._defaultValue        = params._defaultValue.empty() ? params._value : params._defaultValue;
        prop._value               = params._value.empty() ? prop._defaultValue : params._value;
        prop._assetPath           = params._assetPath.path();
        prop._enumType            = params._enumType;
        prop._displayName         = params._displayName;
        prop._group               = params._group;
        prop._tooltip             = params._tooltip;
        prop._shaderKeyword       = params._shaderKeyword;
        prop._collectionPath      = params._collection.path();
        prop._collectionParameter = params._collectionParameter;
        if ( prop._collectionPath.empty() != prop._collectionParameter.empty() )
        {
            SW_LOG_ERROR_ID( "Material.CollectionBindingHalf", "Material property '%#' needs both collection and collectionParameter", prop._name );
            return nullopt;
        }
        prop._min           = params._min;
        prop._max           = params._max;
        prop._bHDR          = params._bHdr ? SW_TRUE : SW_FALSE;
        prop._bSRGB         = params._bSrgb ? SW_TRUE : SW_FALSE;
        prop._bHidden       = params._bHidden ? SW_TRUE : SW_FALSE;
        prop._bAdvanced     = params._bAdvanced ? SW_TRUE : SW_FALSE;
        prop._listEnumEntry = params._listEnumEntry;
        // 불리언 · 키워드 값은 읽을 때 확인한다 — 틀린 글이 패킹 · 순열 계산에서 조용히 false 가 되지 않게.
        const bool bBooleanValue = prop._type == MaterialPropertyType::Bool || ( prop._type == MaterialPropertyType::Keyword && prop._shaderKeyword.empty() == false );
        bool       bUnused{ false };
        if ( bBooleanValue && MaterialPacking::parseBoolToken( prop._value, prop._name, "Material.BooleanValueUnreadable", bUnused ) == false )
            return nullopt;
        // 숫자 값도 읽을 때 확인한다 — 패커가 못 읽는 글을 0 으로 쓰지 않고 거절하므로 로드를 멈춘다. 같은 패커로 확인해 규칙이 하나다.
        const bool bNumericValue = prop._type <= MaterialPropertyType::Int4 || prop._type == MaterialPropertyType::Range || prop._type == MaterialPropertyType::Color;
        // 값 쓰기 도우미는 프로퍼티를 고치지 않으므로 사본(문자열 열 개)을 뜨지 않는다. 방금 비운 칸이라 크기 · 셰이더 타입은 종류 기본이다(`packPropertyIntoBuffer` 가 채우는 값과 같다).
        vector<uint8> listScratch;
        if ( bNumericValue && MaterialPacking::packValueIntoBuffer( prop, prop._value, listScratch ) == false )
            return nullopt;
        return prop;
    }

    void MaterialXML::appendPropertyNodes( XMLNode root, const vector<MaterialProperty>& listProperty )
    {
        const MaterialRootParams rootShape{};
        const XMLNode            list = XMLFields::appendFieldChild( root, rootShape, rootShape._listProperty );
        for ( const MaterialProperty& prop : listProperty )
        {
            const XMLNode                item = list.appendChild( kXMLItemTag );
            MaterialPropertyParams       omitted;
            const MaterialPropertyParams params = MaterialXMLInternal::makePropertyParams( prop, omitted );
            XMLFields::writeProperties( item, &params, &omitted, *MaterialPropertyParams::StaticType() );
            if ( prop._listEnumEntry.empty() )
                continue;
            const XMLNode entries = XMLFields::appendFieldChild( item, params, params._listEnumEntry );
            for ( const MaterialEnumEntry& entry : prop._listEnumEntry )
            {
                XMLFields::writeEveryField( entries.appendChild( kXMLItemTag ), entry );
            }
        }
    }

    MaterialPermutationDef MaterialXML::makePermutation( const MaterialPermutationParams& params )
    {
        MaterialPermutationDef desc;
        desc._quality          = params._quality;
        desc._shaderLOD        = params._shaderLOD;
        desc._usage            = params._usage;
        desc._listAlwaysDefine = params._listAlwaysDefine;
        desc._listStaticSwitch = params._listStaticSwitch;
        for ( const MaterialMultiCompile& multiCompile : params._listMultiCompile )
        {
            if ( multiCompile._selected.empty() == false || multiCompile._listOption.empty() == false )
                desc._listMultiCompile.push_back( multiCompile );
        }
        return desc;
    }

    void MaterialXML::appendPermutationNode( XMLNode root, const MaterialPermutationDef& permutationDesc )
    {
        const MaterialRootParams        rootShape{};
        const XMLNode                   node = XMLFields::appendFieldChild( root, rootShape, rootShape._permutations );
        const MaterialPermutationParams params{ permutationDesc._quality, permutationDesc._shaderLOD, permutationDesc._usage, permutationDesc._listAlwaysDefine, permutationDesc._listStaticSwitch,
                                                permutationDesc._listMultiCompile };
        // 속성 칸은 기본값도 모두 쓴다 — 차이(`DataInheritance::makeDelta`)가 적지 않은 칸을 부모 값으로 읽는다(부모가 켠 스위치를 끈 자식의 `bEnabled="0"`).
        // 목록은 아래가 쓴다(빈 목록은 쓰지 않는다).
        XMLFields::writeEveryAttribute( node, params );
        MaterialXMLInternal::appendStringListItems( node, params, params._listAlwaysDefine );

        if ( params._listStaticSwitch.empty() == false )
        {
            const XMLNode list = XMLFields::appendFieldChild( node, params, params._listStaticSwitch );
            for ( const MaterialStaticSwitch& entry : params._listStaticSwitch )
            {
                XMLFields::writeEveryField( list.appendChild( kXMLItemTag ), entry );
            }
        }

        if ( params._listMultiCompile.empty() == false )
        {
            const XMLNode list = XMLFields::appendFieldChild( node, params, params._listMultiCompile );
            for ( const MaterialMultiCompile& multiCompile : params._listMultiCompile )
            {
                const XMLNode item = list.appendChild( kXMLItemTag );
                XMLFields::writeEveryAttribute( item, multiCompile );
                MaterialXMLInternal::appendStringListItems( item, multiCompile, multiCompile._listOption );
            }
        }
    }

    DataInheritanceSchema MaterialXML::makeInheritanceSchema()
    {
        const MaterialRootParams     rootShape{};
        const MaterialPropertyParams propertyShape{};
        const MaterialStaticSwitch   switchShape{};
        const MaterialMultiCompile   multiCompileShape{};

        DataInheritanceSchema schema{ "MaterialDef" };
        schema._listKeptAttribute.emplace_back( AssetXMLFormat::kXMLAttributeName ); // 판 · 이름은 자기 에셋의 것이다
        schema._listKeptAttribute.push_back( XMLFields::getFieldAttributeName( rootShape, rootShape._name ) );
        schema._bEmptyClears = SW_FALSE;
        DataInheritanceSchema properties{ XMLFields::getFieldAttributeName( rootShape, rootShape._listProperty ) };
        properties._keyAttribute = XMLFields::getFieldAttributeName( propertyShape, propertyShape._name );
        properties._bEmptyClears = SW_FALSE;
        schema._listField.push_back( std::move( properties ) );
        const MaterialPermutationParams& permutationShape = rootShape._permutations;
        DataInheritanceSchema            permutations{ XMLFields::getFieldAttributeName( rootShape, permutationShape ) };
        permutations._bEmptyClears = SW_FALSE;
        permutations._listField.push_back( DataInheritanceSchema::makeKeyedList( XMLFields::getFieldAttributeName( permutationShape, permutationShape._listAlwaysDefine ), DataInheritanceSchema::kTextKey ) );
        permutations._listField.push_back( DataInheritanceSchema::makeKeyedList( XMLFields::getFieldAttributeName( permutationShape, permutationShape._listStaticSwitch ),
                                                                                 XMLFields::getFieldAttributeName( switchShape, switchShape._name ) ) );
        permutations._listField.push_back( DataInheritanceSchema::makeKeyedList( XMLFields::getFieldAttributeName( permutationShape, permutationShape._listMultiCompile ),
                                                                                 XMLFields::getFieldAttributeName( multiCompileShape, multiCompileShape._name ) ) );
        for ( DataInheritanceSchema& list : permutations._listField )
        {
            list._bEmptyClears = SW_FALSE;
        }
        schema._listField.push_back( std::move( permutations ) );
        return schema;
    }

    SW_DATA_INHERITANCE_SCHEMA( MaterialDef, &MaterialXML::makeInheritanceSchema );

    bool MaterialXML::isRenderStateAttribute( const utf8* pName )
    {
        return ContainerUtil::containsIf( FixedRenderState::StaticType()->getProperties(), [pName]( const PropertyInfo& prop )
        { return XMLNode::isSameName( pName, XMLFields::getAttributeName( prop ).c_str() ); } );
    }

    bool MaterialXML::parseRenderProperties( XMLNode root, const MaterialRootParams& rootParams, string_view sourceName, MaterialDef& inoutDesc )
    {
        // 렌더 상태 칸을 0 으로 채운 값과 1 로 채운 값 위에 두 번 읽으면 두 값이 같은 비트가 적은 칸이다(`RenderStateOverride::makeFromReads`). 다른 스키마의 속성은 모르는 칸이 아니다.
        const auto isOtherAttribute = []( const utf8* pName )
        { return isRenderStateAttribute( pName ) == false; };
        const TypeInfo&  stateType = *FixedRenderState::StaticType();
        FixedRenderState overZeros = RenderStateOverride::makeFilledState( 0x00 );
        FixedRenderState overOnes  = RenderStateOverride::makeFilledState( 0xFF );
        // 적지 않은 칸이 채운 값으로 남아야 둘을 견줄 수 있다 — 덮어쓰기 읽기다.
        ValidationContext stateIssues( sourceName );
        const bool        bStateRead = XMLFields::overlayProperties( root, &overZeros, stateType, stateIssues, isOtherAttribute ) &&
                                       XMLFields::overlayProperties( root, &overOnes, stateType, stateIssues, isOtherAttribute );
        (void)stateIssues.report();
        if ( bStateRead == false )
            return false;
        RenderStateOverride stateOverride = RenderStateOverride::makeFromReads( overZeros, overOnes );

        inoutDesc._alphaMode         = rootParams._alphaMode;
        inoutDesc._surfaceModel      = rootParams._surfaceModel;
        inoutDesc._alphaCutoff       = rootParams._alphaCutoff.value_or( MaterialDef{}._alphaCutoff );
        inoutDesc._renderQueue       = rootParams._renderQueue;
        inoutDesc._bTwoSidedLighting = rootParams._bTwoSidedLighting ? SW_TRUE : SW_FALSE;
        inoutDesc._blendPreset       = rootParams._blendPreset;

        bool       bValid = true;
        const auto fail   = [&bValid]
        { bValid = false; };
        // 깊이 테스트는 첨부와 함께 움직인다 — 패스의 PSO 깊이 형식과 렌더 패스가 어긋난다.
        if ( stateOverride.hasDepthTestField() )
        {
            SW_LOG_ERROR_ID( "Material.DepthTestNotOverridable", "%#: enableDepthTest belongs to the pass (it binds the depth attachment) - write depthCompare=\"Always\" to pass every pixel", sourceName );
            fail();
        }
        const bool bNoCull = static_cast<uint8>( stateOverride._mask._cullMode ) != 0 && stateOverride._values._cullMode == CullMode::None;
        if ( rootParams._bTwoSidedLighting && bNoCull == false )
        {
            SW_LOG_ERROR_ID( "Material.TwoSidedLightingNeedsNoCull", "%#: twoSidedLighting lights the back faces - it needs cullMode=\"None\" too", sourceName );
            fail();
        }
        const bool bCutoffChanged = rootParams._alphaCutoff.has_value() && *rootParams._alphaCutoff != MaterialDef{}._alphaCutoff;
        if ( rootParams._alphaMode != MaterialAlphaMode::Mask && bCutoffChanged )
        {
            SW_LOG_ERROR_ID( "Material.AlphaCutoffWithoutMask", "%#: alphaCutoff needs alphaMode=\"Mask\"", sourceName );
            fail();
        }

        // 블렌드 칸: 프리셋(모든 타깃) 또는 타깃 목록이다.
        if ( rootParams._blendPreset.empty() == false && rootParams._listBlendTarget.empty() == false )
        {
            SW_LOG_ERROR_ID( "Material.BlendPresetAndTargets", "%#: blendPreset and _listBlendTarget go separately - write one of them", sourceName );
            fail();
        }
        if ( rootParams._blendPreset.empty() == false )
        {
            const RenderBlendPreset* const pPreset = RenderBlendPresetTable::find( rootParams._blendPreset );
            if ( pPreset != nullptr )
            {
                stateOverride._arrBlendTarget[0] = static_cast<const BlendTargetState&>( *pPreset ); // 프리셋의 이름 칸은 버리고 블렌드 값만 옮긴다
                stateOverride._blendTargetCount  = 1;
            }
            else
            {
                SW_LOG_ERROR_ID( "Material.BlendPresetUnknown", "%#: blendPreset '%#' is not in the blend preset table (EngineDefaultAssets _blendPresets)", sourceName, rootParams._blendPreset );
                fail();
            }
        }
        for ( const BlendTargetState& target : rootParams._listBlendTarget )
        {
            const utf8* const pReason = target.findInvalidReason();
            if ( pReason != nullptr )
            {
                SW_LOG_ERROR_ID( "Material.BlendTargetInvalid", "%#: blend target %#: %#", sourceName, static_cast<uint32>( stateOverride._blendTargetCount ), pReason );
                fail();
            }
            if ( stateOverride._blendTargetCount >= kMaxColorAttachments )
            {
                SW_LOG_ERROR_ID( "Material.TooManyBlendTargets", "%#: more than %# blend targets", sourceName, kMaxColorAttachments );
                fail();
                break;
            }
            stateOverride._arrBlendTarget[stateOverride._blendTargetCount++] = target;
        }
        for ( uint32 targetIndex = 0; targetIndex < stateOverride._blendTargetCount; ++targetIndex )
        {
            // 쓰기 마스크만 바꾸는 것은 불투명도 받는다. 켜진 블렌드만 반투명 배치 목록의 일이다.
            if ( stateOverride._arrBlendTarget[targetIndex]._bEnableBlend != SW_FALSE && rootParams._alphaMode != MaterialAlphaMode::Blend )
            {
                SW_LOG_ERROR_ID( "Material.BlendWithoutAlphaModeBlend", "%#: a blending target needs alphaMode=\"Blend\" - it is what sends the material to the transparent batches", sourceName );
                fail();
                break;
            }
        }

        // 두 칸의 define 은 칸이 낸다 — 직접 적으면 칸과 갈라져 컬링 · 깊이 패스와 맞지 않는다.
        const auto isFieldDefine = []( string_view define )
        { return define == kMaterialAlphaCutoffDefine || define == kMaterialTwoSidedDefine; };
        bool bDefineFound = false;
        for ( const string& define : inoutDesc._permutations._listAlwaysDefine )
        {
            bDefineFound = bDefineFound || isFieldDefine( define );
        }
        for ( const MaterialStaticSwitch& entry : inoutDesc._permutations._listStaticSwitch )
        {
            bDefineFound = bDefineFound || isFieldDefine( entry._keyword );
        }
        if ( bDefineFound )
        {
            SW_LOG_ERROR_ID( "Material.DefineBelongsToField", "%#: %# and %# come from alphaMode=\"Mask\" and twoSidedLighting - do not write them as defines or switches", sourceName, kMaterialAlphaCutoffDefine, kMaterialTwoSidedDefine );
            fail();
        }
        // 포워드 전용 모델의 포워드 전용 define 은 모델이 낸다 — 직접 적으면 모델을 바꿀 때 define 만 남아 G버퍼에 담길 머티리얼이 포워드로 빠진다.
        const bool bForwardOnlyModel = MaterialPermutation::isForwardOnlySurfaceModel( rootParams._surfaceModel );
        bool       bForwardOnlyFound = inoutDesc._permutations.hasAlwaysDefine( kMaterialForwardOnlyDefine );
        for ( const MaterialStaticSwitch& entry : inoutDesc._permutations._listStaticSwitch )
        {
            bForwardOnlyFound = bForwardOnlyFound || entry._keyword == kMaterialForwardOnlyDefine || entry._keywordOff == kMaterialForwardOnlyDefine;
        }
        if ( bForwardOnlyModel && bForwardOnlyFound )
        {
            SW_LOG_ERROR_ID( "Material.ForwardOnlyBelongsToSurfaceModel", "%#: surfaceModel=\"%#\" draws forward-only by itself - do not write %# as a define or switch", sourceName,
                             getEnumName( rootParams._surfaceModel ), kMaterialForwardOnlyDefine );
            fail();
        }
        // 스텐실 예약 비트(실루엣)는 머티리얼이 쓰지도 읽지도 않는다. 적지 않은 마스크를 패스 기본값(0xFF)으로 두면 그 비트를 덮거나 비교에 넣으므로 예약 비트를 뺀 값으로 적는다.
        if ( stateOverride._mask._bEnableStencil != 0 && stateOverride._values._bEnableStencil != SW_FALSE )
        {
            constexpr uint8   kReserved        = FixedRenderState::kReservedStencilBits;
            FixedRenderState& values           = stateOverride._values;
            FixedRenderState& written          = stateOverride._mask;
            const bool        bReservedWritten = ( written._stencilRef != 0 && ( values._stencilRef & kReserved ) != 0 ) ||
                                                 ( written._stencilReadMask != 0 && ( values._stencilReadMask & kReserved ) != 0 ) ||
                                                 ( written._stencilWriteMask != 0 && ( values._stencilWriteMask & kReserved ) != 0 );
            if ( bReservedWritten )
            {
                SW_LOG_ERROR_ID( "Material.StencilReservedBit", "%#: stencil bit %# is reserved for the engine silhouette passes - keep it out of stencilRef, stencilReadMask and stencilWriteMask", sourceName,
                                 static_cast<uint32>( kReserved ) );
                fail();
            }
            if ( written._stencilReadMask == 0 )
            {
                values._stencilReadMask  = static_cast<uint8>( ~kReserved );
                written._stencilReadMask = 0xFFu;
            }
            if ( written._stencilWriteMask == 0 )
            {
                values._stencilWriteMask  = static_cast<uint8>( ~kReserved );
                written._stencilWriteMask = 0xFFu;
            }
        }
        inoutDesc._renderStateOverride = stateOverride;
        return bValid;
    }

    void MaterialXML::appendRenderProperties( XMLNode root, const MaterialDef& desc )
    {
        // 적은 칸의 비트를 뒤집은 값을 "기본값" 으로 넘기면 적은 칸만 다르다 — 적지 않은 칸은 쓰이지 않는다.
        const FixedRenderState& values   = desc._renderStateOverride._values;
        const FixedRenderState& mask     = desc._renderStateOverride._mask;
        FixedRenderState        flipped  = values;
        const uint8*            pMask    = reinterpret_cast<const uint8*>( &mask );
        uint8*                  pFlipped = reinterpret_cast<uint8*>( &flipped );
        for ( size_t byteIndex = 0; byteIndex < sizeof( FixedRenderState ); ++byteIndex )
        {
            pFlipped[byteIndex] = static_cast<uint8>( pFlipped[byteIndex] ^ pMask[byteIndex] );
        }
        XMLFields::writeProperties( root, &values, &flipped, *FixedRenderState::StaticType() );
        // 프리셋이 있으면 덮어쓰기의 블렌드 칸은 프리셋이 채운 것이라 목록으로 쓰지 않는다(`blendPreset` 이 따로 쓰인다).
        const RenderStateOverride& stateOverride = desc._renderStateOverride;
        if ( desc._blendPreset.empty() == false || stateOverride._blendTargetCount == 0 )
            return;
        const MaterialRootParams rootShape{};
        const XMLNode            list = XMLFields::appendFieldChild( root, rootShape, rootShape._listBlendTarget );
        for ( uint32 targetIndex = 0; targetIndex < stateOverride._blendTargetCount; ++targetIndex )
        {
            XMLFields::writeEveryField( list.appendChild( BlendTargetState::StaticType()->_name.c_str() ), stateOverride._arrBlendTarget[targetIndex] );
        }
    }
} // namespace sw
