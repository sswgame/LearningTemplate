#include "pch.h"

#include "Editor/Common/Asset/ModelImport/ModelImportConfig.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Config/EditorPaths.h"

#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/World/Destruction/Fracture/FractureSettings.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 해시 글에 글 칸 @p field 를 덧붙입니다. 구분자(`;` · `,`)와 `\` 앞에 `\` 를 붙여 이웃 칸 · 목록 원소와 경계가 섞이지 않게 한다(클립 `a,b` 하나와 `a` · `b` 둘이 같은 글이 되지 않는다).
         * @details 구분자가 없는 이름은 글이 그대로라 이미 쓴 스탬프가 그대로 맞는다.
         */
        void appendHashField( string& inoutText, string_view field )
        {
            for ( const utf8 character : field )
            {
                if ( CharUtil::isAnyOf( character, "\\,;" ) )
                    inoutText.push_back( '\\' );
                inoutText.push_back( character );
            }
        }

        /** @brief 오류 문장에 쓰는 규칙 이름입니다. 이름이 없으면 목록 번호입니다. */
        string describeRuleInternal( const string& name, size_t ruleIndex )
        {
            StringBuilder<constant::buffer::kMax128> nameBuilder;
            if ( name.empty() )
                nameBuilder.appendFormat( "#%#", static_cast<uint32>( ruleIndex ) );
            else
                nameBuilder.appendFormat( "'%#'", name );
            return nameBuilder.toString();
        }
    } // namespace

    string ModelImportRule::makeAnimationHashText() const
    {
        string text = "anim=";
        text += _bImportAnimations == SW_TRUE ? "1" : "0";
        text += ";attach=";
        text += _bImportAttachments == SW_TRUE ? "1" : "0";
        if ( _bImportMaterials == SW_FALSE )
            text += ";materials=0"; // 켠 값(기본)은 섞지 않는다 — 이 칸이 생기기 전의 스탬프가 그대로 맞는다
        if ( _bPartialSkeleton == SW_TRUE )
            text += ";partial=1"; // 끈 값(기본)은 섞지 않는다
        text += ";codec=";
        appendHashField( text, _animationCodec );
        text += ";root=";
        appendHashField( text, _rootMotionBone );
        text += ";clips=";
        for ( const string& clipName : _listClipName )
        {
            appendHashField( text, clipName );
            text.push_back( ',' );
        }
        text += ";body=";
        appendHashField( text, _bodySurface );
        const float32 arrValue[4] = { _animationSampleRate, _animationPrecision, _animationShellDistance, _bodySurfaceDistance };
        for ( const float32 value : arrValue )
        {
            text += ";";
            StringUtil::appendNumber( text, BitUtil::floatToBits( value ) ); // 실수는 비트 그대로 쓴다 — 글자로 반올림하면 작은 변경이 같은 해시가 된다
        }
        appendClipOptionText( text );
        return text;
    }

    void ModelImportRule::appendClipOptionText( string& inoutText ) const
    {
        if ( _animationKeyFrameStripThreshold > 0.0f )
            StringBuilder<>::appendFormatTo( inoutText, ";strip=%#", BitUtil::floatToBits( _animationKeyFrameStripThreshold ) );
        if ( _animationCurveTolerance > 0.0f )
            StringBuilder<>::appendFormatTo( inoutText, ";curve=%#", BitUtil::floatToBits( _animationCurveTolerance ) );
    }

    string ModelImportRule::makeClipParamsText() const
    {
        string text = "codec=";
        appendHashField( text, _animationCodec );
        text += ";root=";
        appendHashField( text, _rootMotionBone );
        StringBuilder<>::appendFormatTo( text, ";rate=%#;precision=%#;shell=%#", BitUtil::floatToBits( _animationSampleRate ), BitUtil::floatToBits( _animationPrecision ),
                                         BitUtil::floatToBits( _animationShellDistance ) );
        appendClipOptionText( text );
        return text;
    }

    string ModelImportRule::makeFractureHashText() const
    {
        if ( _bFracture == SW_FALSE )
            return {};
        string text = "fracture=";
        // 원본 해시에 섞는 이름은 열거자 이름이다(임포트 규칙 JSON 의 철자와 같다). 열거자 이름을 바꾸면 파쇄 모델을 모두 다시 임포트한다.
        text += getEnumName( _fracture._pattern );
        text += ";volume=";
        text += getEnumName( _fracture._volume );
        StringBuilder<>::appendFormatTo( text, ";pieces=%#;seed=%#;hull=%#;levels=", _fracture._pieceCount, _fracture._seed, _fracture._maxHullPoint );
        for ( const uint32 count : _fracture._listLevelCount )
        {
            StringUtil::appendNumber( text, count );
            text.push_back( ',' );
        }
        text += ";slices=";
        for ( const uint32 count : _fracture._arrSliceCount )
        {
            StringUtil::appendNumber( text, count );
            text.push_back( ',' );
        }
        const float32 arrValue[11] = { _fracture._impactPoint._x, _fracture._impactPoint._y, _fracture._impactPoint._z, _fracture._clusterRadius,
                                       _fracture._clusterFraction, _fracture._sliceJitter, _fracture._interiorUvScale, _fracture._interiorColor._r,
                                       _fracture._interiorColor._g, _fracture._interiorColor._b, _fracture._interiorColor._a };
        for ( const float32 value : arrValue )
        {
            text += ";";
            StringUtil::appendNumber( text, BitUtil::floatToBits( value ) );
        }
        return text;
    }

    ModelImportConfig::ModelImportConfig()
        : _listRule{}
    {
    }

    bool ModelImportConfig::loadFromFile( const AbsolutePath& configPath )
    {
        _listRule.clear();
        string text;
        if ( FileUtil::readOptionalTextFile( configPath, text ) != ReadResult::Read || text.empty() )
        {
            SW_LOG_ERROR_ID( "ModelImportConfig.FailedReadModelImportConfigFile", "Failed to read ModelImportConfig file: %#", configPath.str() );
            return false;
        }
        return load( text );
    }

    bool ModelImportConfig::load( string_view text )
    {
        _listRule.clear();
        JSONDocument doc;
        if ( doc.parse( text ) == false )
        {
            SW_LOG_ERROR_ID( "ModelImportConfig.FailedParseModelImportConfigJSON", "Failed to parse ModelImportConfig JSON." );
            return false;
        }
        const JSONValue root = doc.getRoot();
        if ( root.isObject() == false )
        {
            SW_LOG_ERROR_ID( "ModelImportConfig.ModelImportConfigRootNotObject", "ModelImportConfig root is not an object." );
            return false;
        }
        if ( JSONFields::hasOnlyKnownKeys( root, { "rules" }, "ModelImportConfig" ) == false )
            return false;

        // 규칙이 조용히 기본값이 되면 임포트 결과가 말없이 바뀐다 — 망가진 규칙은 설정 전체를 거부한다.
        const JSONValue rulesValue = root.get( "rules" );
        const size_t    ruleCount  = rulesValue.isArray() ? rulesValue.size() : 0;
        for ( size_t ruleIndex = 0; ruleIndex < ruleCount; ++ruleIndex )
        {
            const JSONValue ruleValue = rulesValue.at( ruleIndex );
            if ( ruleValue.isObject() == false )
            {
                SW_LOG_ERROR_ID( "ModelImportConfig.ModelImportConfigRuleNotObject", "ModelImportConfig rule %# is not an object.", ruleIndex );
                _listRule.clear();
                return false;
            }

            // 망가진 규칙은 설정 전체를 거부한다(위 주석). 키 · 값 · 범위는 `PROPERTY` 가 정본이다.
            ModelImportRule                          rule;
            StringBuilder<constant::buffer::kMax256> sourceBuilder;
            sourceBuilder.appendFormat( "ModelImportConfig rule %#", ruleIndex );
            if ( readRuleKeys( ruleValue, rule, sourceBuilder.view() ) == false )
            {
                _listRule.clear();
                return false;
            }
            _listRule.push_back( rule );
        }

        for ( size_t ruleIndex = 0; ruleIndex < _listRule.size(); ++ruleIndex )
        {
            // 한 파일 예외는 그 에셋의 서술에 든다 — 규칙 파일에 두면 옮기거나 이름을 바꿀 때 조용히 빗나간다.
            const ModelImportRule& rule    = _listRule[ruleIndex];
            const string_view      pattern = rule._filter.findSingleFilePattern();
            if ( pattern.empty() == false )
            {
                SW_LOG_ERROR_ID( "AssetImportConfig.SingleFilePattern", "ModelImportConfig: rule %# includes the single file '%#'. Put a one-file exception in that asset's .meta (_listImportOverride), not in the folder rules.",
                                 describeRuleInternal( rule._name, ruleIndex ).c_str(), pattern );
                _listRule.clear();
                return false;
            }
            // 조건 없는 규칙은 나머지를 받는 규칙이라 맨 끝에 하나만 둔다. 중간에 있으면 순서가 뜻을 갖는 설정으로 읽히므로 오류로 멈춘다.
            if ( rule._filter.isCatchAll() && ruleIndex + 1 < _listRule.size() )
            {
                SW_LOG_ERROR_ID( "ModelImportConfig.ModelImportConfigRuleNoCondition", "ModelImportConfig: rule #%# ('%#') has no condition, so it takes every path no other rule matches. Put the unconditional rule at the very end of the list, once.",
                                 static_cast<uint32>( ruleIndex ), rule._name.c_str() );
                _listRule.clear();
                return false;
            }
        }
        return true;
    }

    bool ModelImportConfig::readRuleKeys( const JSONValue& ruleValue, ModelImportRule& inoutRule, string_view source )
    {
        bool bRead = JSONFields::overlayProperties( ruleValue, inoutRule, source ); // .meta 덮어쓰기가 고른 규칙 위에 얹는다
        if ( ruleValue.has( "fracture" ) )
            inoutRule._bFracture = SW_TRUE;
        if ( ruleValue.has( "impostor" ) )
            inoutRule._bImpostor = SW_TRUE;
        if ( bRead && ruleValue.has( "lods" ) )
        {
            inoutRule._listLOD.clear(); // 서술의 `lods` 는 규칙의 단계를 통째로 바꾼다(단계 사이 순서 검사가 한 목록 안에서만 뜻이 있다)
            bRead = parseLODKeys( ruleValue.get( "lods" ), inoutRule );
        }
        // 경로 조건은 읽는 경계에서 한 번 `/마디/` 로 다듬는다(`matchesPath` 가 원본마다 다시 다듬지 않는다).
        if ( bRead && inoutRule._filter.normalizePaths() == false )
        {
            SW_LOG_ERROR_ID( "ModelImportConfig.ModelImportConfigRuleEmptyPath", "%#: includePaths · excludePaths has an entry with no folder name.", source );
            bRead = false;
        }
        const IAnimationCodec* pCodec = AnimationCodecRegistry::findCodecByName( inoutRule._animationCodec );
        if ( bRead && pCodec == nullptr )
        {
            SW_LOG_ERROR_ID( "ModelImportConfig.ModelImportConfigRuleUnknownAnimation", "ModelImportConfig rule '%#': unknown animationCodec '%#' (raw | acl).", inoutRule._name.c_str(),
                             inoutRule._animationCodec.c_str() );
            bRead = false;
        }
        // raw 는 모든 표본을 그대로 쓴다. 문턱을 받아 두면 키프레임이 빠지지 않는데 빠졌다고 읽힌다.
        const bool bStripWithoutACL = bRead && inoutRule._animationKeyFrameStripThreshold > 0.0f && pCodec->getID() != AnimationCodecID::ACL;
        if ( bStripWithoutACL )
        {
            SW_LOG_ERROR_ID( "ModelImportConfig.KeyFrameStripNeedsACL", "%#: animationKeyFrameStripThreshold 는 acl 코덱만 씁니다(지금 코덱 '%#')", source, inoutRule._animationCodec );
            bRead = false;
        }
        return bRead;
    }

    bool ModelImportConfig::parseLODKeys( const JSONValue& lodsValue, ModelImportRule& inoutRule )
    {
        fixed_string<constant::buffer::kMax256> context;
        formatTruncated( context, "ModelImportConfig rule '%#' lods", inoutRule._name );
        if ( lodsValue.isArray() == false )
        {
            SW_LOG_ERROR_ID( "ModelImportConfig.MustArrayObjects", "%#: must be an array of objects.", context.c_str() );
            return false;
        }
        float32 previousRatio = 1.0f;
        for ( size_t lodIndex = 0; lodIndex < lodsValue.size(); ++lodIndex )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "%# %#", context, lodIndex );
            auto [lod, bRead]    = JSONFields::readProperties<ModelImportLODRule>( lodsValue.at( lodIndex ), textBuilder.view() );
            const bool bRatio    = 0.0f < lod._triangleRatio && lod._triangleRatio < previousRatio;
            const bool bValidLOD = bRead && bRatio && lod._maxError >= 0.0f;
            if ( bValidLOD == false )
            {
                SW_LOG_ERROR_ID( "ModelImportConfig.EntryNeedsNumbersTriangle", "%#: entry %# needs numbers with 0 < triangleRatio < %# and maxError >= 0.", context.c_str(), lodIndex, previousRatio );
                return false;
            }
            previousRatio = lod._triangleRatio;
            inoutRule._listLOD.push_back( lod );
        }
        return true;
    }

    string ModelImportRule::makeImpostorHashText() const
    {
        if ( _bImpostor == SW_FALSE )
            return {};
        StringBuilder<constant::buffer::kMax64> text;
        text.appendFormat( "impostor=%#,%#", _impostor._framesPerAxis, _impostor._frameResolution );
        return text.toString();
    }

    string ModelImportRule::makeLODHashText() const
    {
        if ( _listLOD.empty() )
            return {};
        string text = "lods=";
        for ( const ModelImportLODRule& lod : _listLOD )
        {
            const float32 arrValue[2] = { lod._triangleRatio, lod._maxError };
            for ( const float32 value : arrValue )
            {
                StringUtil::appendNumber( text, BitUtil::floatToBits( value ) );
                text.push_back( ',' );
            }
            text += ";";
        }
        return text;
    }

    ModelImportRuleMatch ModelImportConfig::findMatchingRule( string_view relativePath ) const
    {
        // 조건 없는 규칙(`isCatchAll`)은 겹침 검사에서 빼고, 조건 있는 규칙이 하나도 맞지 않을 때만 받는다. 조건 있는 규칙이 둘 이상 맞으면 순서로 고르지 않고 오류다.
        ModelImportRuleMatch match{};
        const size_t         ruleCount     = _listRule.size();
        size_t               firstIndex    = ruleCount;
        size_t               catchAllIndex = ruleCount;
        for ( size_t ruleIndex = 0; ruleIndex < ruleCount; ++ruleIndex )
        {
            const ModelImportRule& rule = _listRule[ruleIndex];
            if ( rule._filter.matchesPath( relativePath ) == false )
                continue;
            if ( rule._filter.isCatchAll() )
            {
                if ( catchAllIndex == ruleCount )
                    catchAllIndex = ruleIndex;
                continue;
            }
            if ( firstIndex != ruleCount )
            {
                StringBuilder<constant::buffer::kMax512> errorBuilder;
                errorBuilder.appendFormat( "ModelImportConfig: '%#' matches both rule %# and rule %#. Narrow one of them with exclude_patterns.", relativePath,
                                           describeRuleInternal( _listRule[firstIndex]._name, firstIndex ), describeRuleInternal( rule._name, ruleIndex ) );
                match._error = errorBuilder.toString();
                return match;
            }
            firstIndex = ruleIndex;
        }
        const size_t chosenIndex = firstIndex != ruleCount ? firstIndex : catchAllIndex;
        if ( chosenIndex != ruleCount )
        {
            match._rule     = _listRule[chosenIndex];
            match._bMatched = true;
        }
        return match;
    }

    vector<string> ModelImportConfig::findRulesMatchingNothing( const vector<string>& listAssetPath ) const
    {
        vector<string> listDead;
        for ( size_t ruleIndex = 0; ruleIndex < _listRule.size(); ++ruleIndex )
        {
            const ModelImportRule& rule = _listRule[ruleIndex];
            if ( rule._filter.isCatchAll() )
                continue;
            const bool bMatchesSome = ContainerUtil::containsIf( listAssetPath, [&rule]( const string& assetPath )
            { return rule._filter.matchesPath( assetPath ); } );
            if ( bMatchesSome == false )
                listDead.push_back( describeRuleInternal( rule._name, ruleIndex ) );
        }
        return listDead;
    }

    ModelImportRuleMatch ModelImportConfig::resolveRule( string_view relativePath, const vector<AssetImportOverride>& listOverride ) const
    {
        ModelImportRuleMatch match = findMatchingRule( relativePath );
        if ( match.hasError() || listOverride.empty() )
            return match;
        StringBuilder<constant::buffer::kMax256> labelBuilder;
        labelBuilder.appendFormat( "ModelImportConfig override of '%#'", relativePath );
        const string_view    label = labelBuilder.view();
        JSONDocument         doc;
        const expected<void> built = AssetImportPathFilter::makeOverrideObject( listOverride, doc );
        if ( built.has_value() == false )
        {
            match._error = AssetImportPathFilter::describeOverrideError( label, built.error() );
            return match;
        }
        if ( readRuleKeys( doc.getRoot(), match._rule, label ) == false )
        {
            StringBuilder<constant::buffer::kMax512> errorBuilder;
            errorBuilder.appendFormat( "%#: an import override in the .meta is not a model rule setting or its value cannot be read (see the error above).", label );
            match._error = errorBuilder.toString();
        }
        return match;
    }

    AbsolutePath ModelImportConfig::makeDefaultConfigPath()
    {
        return ProcessRoots::get()._project.join( config::kDirConfigEditor ).join( EditorPaths::kModelImportConfigFileName );
    }
} // namespace sw::editor
