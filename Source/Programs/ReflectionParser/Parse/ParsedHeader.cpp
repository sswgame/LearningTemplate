#include "pch.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"

#include "Core/Base/TypeAliases.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Emit/LayoutSchema/LayoutSchemaGenerator.h"
#include "Programs/ReflectionParser/TypeMap/TypeSpelling.h"

#include <cstdio>

namespace sw
{
    namespace
    {
        /** @brief `타입 이름 = 기본값` 꼴로 인자 목록을 씁니다. */
        void appendParameterList( StringBuilder<constant::buffer::kMax8192>& out, const vector<ParsedParameterInfo>& listParameter )
        {
            for ( size_t paramIndex = 0; paramIndex < listParameter.size(); ++paramIndex )
            {
                const ParsedParameterInfo& parameter = listParameter[paramIndex];
                out.appendFormat( "%#%#", paramIndex == 0 ? "" : ", ", parameter._typeName );
                if ( parameter._name.empty() == false )
                    out.appendFormat( " %#", parameter._name );
                if ( parameter._defaultValue.empty() == false )
                    out.appendFormat( " = %#", parameter._defaultValue );
            }
        }
    } // namespace

    vector<ParsedRangeTerm> ParsedRangeExpr::splitTerms( const string_view text )
    {
        vector<ParsedRangeTerm> listTerm;
        for ( const string_view part : StringUtil::split( text, ",", StringUtil::kSplitTrimDropEmpty ) )
        {
            ParsedRangeTerm& term = listTerm.emplace_back();
            term._text            = part;
            term._number          = 0.0;
            term._kind            = RangeTermKind::Invalid;
            term._bNegate         = SW_FALSE;
            if ( StringUtil::parseDouble( part, term._number ) )
            {
                term._kind = RangeTermKind::Number;
                continue;
            }
            const bool bNegate = part.front() == '-';
            term._bNegate      = bNegate ? SW_TRUE : SW_FALSE;
            term._name         = bNegate ? part.substr( 1 ) : part;
            // 필드 이름은 `_` 로 시작한다(필드 이름 규칙). 그 밖의 이름은 상수다.
            if ( term._name.empty() == false && term._name.front() == '_' )
                term._kind = StringUtil::isIdentifier( term._name ) ? RangeTermKind::Field : RangeTermKind::Invalid;
            else if ( TypeSpelling::isScopedIdentifier( term._name ) )
                term._kind = RangeTermKind::Constant;
        }
        return listTerm;
    }

    ParsedEditCondition ParsedEditCondition::split( const string_view text )
    {
        ParsedEditCondition condition{};
        const string_view   trimmed          = StringUtil::trim( text );
        const size_t        equalsPosition   = trimmed.find( "==" );
        const size_t        operatorPosition = equalsPosition != string_view::npos ? equalsPosition : trimmed.find( "!=" );
        string_view         subject          = trimmed;
        if ( operatorPosition != string_view::npos )
        {
            subject          = StringUtil::trim( trimmed.substr( 0, operatorPosition ) );
            condition._op    = trimmed.substr( operatorPosition, 2 );
            condition._value = StringUtil::trim( trimmed.substr( operatorPosition + 2 ) );
        }
        const bool bNegate = subject.empty() == false && subject.front() == '!';
        condition._bNegate = bNegate ? SW_TRUE : SW_FALSE;
        condition._subject = bNegate ? StringUtil::trim( subject.substr( 1 ) ) : subject;
        return condition;
    }

    void ParsedHeader::printDump( const string& inputFile, const LayoutSchemaGenerator& layoutSchema ) const
    {
        StringBuilder<constant::buffer::kMax8192> out;
        out.appendFormat( "== %#\n", inputFile );
        for ( size_t typeIndex = 0; typeIndex < _listType.size(); ++typeIndex )
        {
            const ParsedTypeInfo& type = _listType[typeIndex];
            out.appendFormat( "REFLECT %#", type._fullyQualifiedName );
            if ( type._parentFQN.empty() == false )
                out.appendFormat( " : %#", type._parentFQN );
            if ( type._bComponentFactory == SW_TRUE )
                out.append( "  [component factory]" );
            if ( type._bAbstract == SW_TRUE )
                out.append( "  [abstract]" );
            if ( type._bStatic == SW_TRUE )
                out.append( "  [static]" );
            if ( type._readValidate.empty() == false )
                out.appendFormat( "  ReadValidate=%#", type._readValidate );
            out.append( "\n" );
            for ( const ParsedPropertyInfo& prop : type._listProperty )
            {
                out.appendFormat( "  PROPERTY %# : %#", prop._name, prop._typeName );
                if ( prop._bIsBitField == SW_TRUE )
                    out.append( "  [bit field - located at runtime]" );
                else if ( prop._bIsAccessor == SW_TRUE )
                    out.appendFormat( "  [accessor %#()]", prop._memberName );
                const ParsedContainerNode& container = prop._container;
                if ( container._bIsContainer == SW_TRUE )
                {
                    out.appendFormat( "  [container %#", container._containerType );
                    if ( container._keyTypeName.empty() == false )
                        out.appendFormat( " key=%#", container._keyTypeName );
                    if ( container._elementTypeName.empty() == false )
                        out.appendFormat( " element=%#", container._elementTypeName );
                    out.append( "]" );
                }
                if ( prop._bHasMinRange == SW_TRUE )
                    out.appendFormat( "  Min=%#", prop._minRange );
                if ( prop._bHasMaxRange == SW_TRUE )
                    out.appendFormat( "  Max=%#", prop._maxRange );
                if ( prop._bHasMaxCount == SW_TRUE )
                    out.appendFormat( "  MaxCount=%#", prop._maxCount );
                if ( prop._defaultValue.empty() == false )
                    out.appendFormat( "  Default=\"%#\"", prop._defaultValue );
                if ( prop._bAssetPath == SW_TRUE )
                    out.appendFormat( "  [asset %#]", prop._assetType.empty() ? "any" : prop._assetType.c_str() );
                const pair<uint8, const utf8*> arrFlag[] = {
                    {       prop._bReadOnly,        "ReadOnly"},
                    {      prop._bTransient,       "Transient"},
                    {   prop._bXMLAttribute,    "XMLAttribute"},
                    {    prop._bSkipIfEmpty,     "SkipIfEmpty"},
                    {       prop._bRequired,        "Required"},
                    {     prop._bInheritKey,      "InheritKey"},
                    {prop._bHideInInspector, "HideInInspector"},
                    {     prop._bReplicated,      "Replicated"},
                    {       prop._bSaveGame,        "SaveGame"},
                    {   prop._bRuntimeState,    "RuntimeState"},
                    {         prop._bInterp,          "Interp"},
                    {       prop._bColorHDR,        "ColorHDR"},
                    {      prop._bMultiline,       "Multiline"},
                };
                for ( const auto& [bSet, pFlagName] : arrFlag )
                {
                    if ( bSet == SW_TRUE )
                        out.appendFormat( "  [%#]", pFlagName );
                }
                if ( prop._bHasUIMinRange == SW_TRUE )
                    out.appendFormat( "  UIMin=%#", prop._uiMinRange );
                if ( prop._bHasUIMaxRange == SW_TRUE )
                    out.appendFormat( "  UIMax=%#", prop._uiMaxRange );
                if ( prop._units.empty() == false )
                    out.appendFormat( "  Units=%#", prop._units );
                if ( prop._editCondition.empty() == false )
                    out.appendFormat( "  EditCondition=\"%#\"%#", prop._editCondition, prop._bEditConditionHides == SW_TRUE ? "(hides)" : "" );
                if ( prop._fileFilter.empty() == false )
                    out.appendFormat( "  FileFilter=\"%#\"", prop._fileFilter );
                if ( prop._watch.empty() == false )
                    out.appendFormat( "  [Watch=%#]", prop._watch );
                if ( prop._repNotify.empty() == false )
                    out.appendFormat( "  RepNotify=%#%#", prop._repNotify, prop._bRepNotifyTakesOldValue == SW_TRUE ? "(old)" : "()" );
                for ( const string& alias : prop._listAlias )
                {
                    out.appendFormat( "  alias=%#", alias );
                }
                out.append( "\n" );
            }
            for ( const ParsedFunctionInfo& method : type._listMethod )
            {
                out.appendFormat( "  FUNCTION %#(", method._name );
                appendParameterList( out, method._listParameter );
                out.appendFormat( ") -> %#", method._returnTypeName.empty() ? "void" : method._returnTypeName.c_str() );
                if ( method._bStatic == SW_TRUE )
                    out.append( "  [static]" );
                if ( method._bCallInEditor == SW_TRUE )
                    out.append( "  [CallInEditor]" );
                if ( method._bExec == SW_TRUE )
                    out.append( "  [Exec]" );
                if ( method._editorPreview.empty() == false )
                    out.appendFormat( "  [EditorPreview=%#]", method._editorPreview );
                if ( method._devCommand.empty() == false )
                    out.appendFormat( "  [DevCommand=%#]", method._devCommand );
                if ( method._watch.empty() == false )
                    out.appendFormat( "  [Watch=%#]", method._watch );
                if ( method._clock.empty() == false )
                    out.appendFormat( "  [Clock=%#]", method._clock );
                if ( method._bConstructor == SW_TRUE )
                    out.append( "  [constructor]" );
                out.append( "\n" );
            }
            for ( const ParsedEventInfo& event : type._listEvent )
            {
                out.appendFormat( "  EVENT %#(", event._annotation._name );
                appendParameterList( out, event._listParameter );
                out.append( ")\n" );
            }
            out.appendFormat( "%#\n", layoutSchema.makeDumpLine( typeIndex ) );
        }
        for ( const ParsedEnumInfo& enumInfo : _listEnum )
        {
            out.appendFormat( "ENUM %# : %#%#\n", enumInfo._fullyQualifiedName, enumInfo._underlyingType,
                              enumInfo._bIsBitFlag == SW_TRUE ? "  [Flags]" : "" );
            for ( const ParsedEnumeratorInfo& enumerator : enumInfo._listEnumerator )
            {
                out.appendFormat( "  %# = %#\n", enumerator._name, enumerator._value );
            }
        }
        (void)std::fwrite( out.c_str(), 1, out.size(), stdout );
        (void)std::fflush( stdout );
    }
} // namespace sw
