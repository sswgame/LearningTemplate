#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Graphics/Material/MaterialPacking.h"

namespace sw
{
    namespace
    {
        struct MaterialGraphNodeRegistryInternal
        {
            /** @brief @p text 에서 다음 `|` 앞까지를 떼어 냅니다. 남은 글이 없으면 false 입니다. */
            static bool takeEntry( string_view& inoutText, string_view& outEntry )
            {
                if ( inoutText.empty() )
                    return false;
                const size_t separator = inoutText.find( '|' );
                outEntry               = inoutText.substr( 0, separator );
                inoutText              = separator == string_view::npos ? string_view{} : inoutText.substr( separator + 1 );
                return true;
            }

            /** @brief `Name:type` 머리와 `=` 뒤 글로 나눕니다. 콜론이 없으면 false 입니다. */
            static bool splitDeclaration( string_view entry, string_view& outName, string_view& outType, string_view& outRest )
            {
                const size_t colon = entry.find( ':' );
                if ( colon == string_view::npos || colon == 0 )
                    return false;
                const size_t equals = entry.find( '=', colon );
                outName             = entry.substr( 0, colon );
                outType             = entry.substr( colon + 1, equals == string_view::npos ? string_view::npos : equals - colon - 1 );
                outRest             = equals == string_view::npos ? string_view{} : entry.substr( equals + 1 );
                return true;
            }
        };
    } // namespace

    SW_DEFINE_REGISTRATION_LIST( MaterialGraphNodeKind::getEntries, const MaterialGraphNodeKind, "MaterialGraphNodeKinds", RegistrationOrder::Insertion, true )

    MaterialGraphNodeKind::MaterialGraphNodeKind( const utf8* pName, const utf8* pCategory, const utf8* pInputs, const utf8* pOutputs, const utf8* pSettings, const utf8* pParameter, MaterialGraphNodeRole role,
                                                  const utf8* pInclude, const utf8* pSource, MaterialGraphNodeDomain domain )
        : _pName{ pName }
        , _pCategory{ pCategory }
        , _pProblem{ nullptr }
        , _parameterHLSLType{}
        , _include{ pInclude }
        , _source{ pSource }
        , _parameterPropertyType{ MaterialPropertyKind::Unknown }
        , _arrInput{}
        , _arrOutput{}
        , _arrSetting{}
        , _inputCount{ 0 }
        , _outputCount{ 0 }
        , _settingCount{ 0 }
        , _role{ role }
        , _domain{ domain }
    {
        using Internal = MaterialGraphNodeRegistryInternal;
        string_view text{ pInputs };
        string_view entry;
        string_view name;
        string_view type;
        string_view rest;
        while ( Internal::takeEntry( text, entry ) )
        {
            if ( _inputCount >= kMaxInput || Internal::splitDeclaration( entry, name, type, rest ) == false )
            {
                _pProblem = "too many inputs or an input without name:type";
                break;
            }
            if ( MaterialGraphNodeRegistry::parsePinDecl( entry, _arrInput[_inputCount++] ) == false )
                _pProblem = "an input has an unknown type";
        }
        text = pOutputs;
        while ( Internal::takeEntry( text, entry ) )
        {
            if ( _outputCount >= kMaxOutput || Internal::splitDeclaration( entry, name, type, rest ) == false )
            {
                _pProblem = "too many outputs or an output without name:type";
                break;
            }
            _arrOutput[_outputCount++] = MaterialGraphOutputDecl{ name, rest, MaterialGraphNodeRegistry::parseValueType( type ) };
            if ( _arrOutput[_outputCount - 1]._type == MaterialGraphValueKind::Invalid )
                _pProblem = "an output has an unknown type";
        }
        text = pSettings;
        while ( Internal::takeEntry( text, entry ) )
        {
            if ( _settingCount >= kMaxSetting || Internal::splitDeclaration( entry, name, type, rest ) == false )
            {
                _pProblem = "too many settings or a setting without name:type";
                break;
            }
            _arrSetting[_settingCount++] = MaterialGraphSettingDecl{ name, rest, MaterialGraphNodeRegistry::parseValueType( type ) };
            if ( _arrSetting[_settingCount - 1]._type == MaterialGraphValueKind::Invalid )
                _pProblem = "a setting has an unknown type";
        }
        const string_view parameter{ pParameter };
        if ( parameter.empty() == false )
        {
            const size_t colon = parameter.find( ':' );
            if ( colon == string_view::npos )
            {
                _pProblem = "the parameter spec is not hlslType:propertyType";
            }
            else
            {
                uint32 ignoredSize{ 0 };
                _parameterHLSLType     = parameter.substr( 0, colon );
                _parameterPropertyType = MaterialPacking::stringToType( parameter.substr( colon + 1 ), ignoredSize );
                if ( _parameterPropertyType == MaterialPropertyKind::Unknown )
                    _pProblem = "the parameter spec names an unknown property type";
            }
        }
        if ( NamedEntryRegistry<MaterialGraphNodeKind>::registerEntry( this ) == false )
            _pProblem = "the kind name is empty or already registered";
    }

    MaterialGraphNodeKind::~MaterialGraphNodeKind()
    {
        NamedEntryRegistry<MaterialGraphNodeKind>::unregisterEntry( this ); // 등록을 거절당한 종류는 빠질 것이 없다
    }

    optional<uint32> MaterialGraphNodeKind::findInputIndex( string_view name ) const
    {
        for ( uint32 index = 0; index < _inputCount; ++index )
        {
            if ( _arrInput[index]._name == name )
                return index;
        }
        return nullopt;
    }

    const MaterialGraphSettingDecl* MaterialGraphNodeKind::findSetting( string_view name ) const
    {
        for ( uint32 index = 0; index < _settingCount; ++index )
        {
            if ( _arrSetting[index]._name == name )
                return &_arrSetting[index];
        }
        return nullptr;
    }

    void MaterialGraphNodeRegistry::collectKinds( vector<const MaterialGraphNodeKind*>& outListKind )
    {
        outListKind.clear();
        for ( const MaterialGraphNodeKind* pKind : MaterialGraphNodeKind::getEntries().getItems() )
        {
            outListKind.push_back( pKind );
        }
    }

    void MaterialGraphNodeRegistry::collectProblems( vector<string>& outListProblem )
    {
        for ( const MaterialGraphNodeKind* pKind : MaterialGraphNodeKind::getEntries().getItems() )
        {
            if ( pKind->getProblem() != nullptr )
            {
                string problem{ pKind->getName() };
                problem.append( ": " ).append( pKind->getProblem() );
                outListProblem.push_back( std::move( problem ) );
            }
        }
    }

    bool MaterialGraphNodeRegistry::parsePinDecl( string_view entry, MaterialGraphPinDecl& outPin )
    {
        string_view name;
        string_view type;
        string_view rest;
        if ( MaterialGraphNodeRegistryInternal::splitDeclaration( entry, name, type, rest ) == false )
            return false;
        const bool        bRequired = type.empty() == false && type.back() == '!';
        const string_view plainType = bRequired ? type.substr( 0, type.size() - 1 ) : type;
        outPin                      = MaterialGraphPinDecl{ name, rest, parseValueType( plainType ), bRequired };
        return outPin._type != MaterialGraphValueKind::Invalid;
    }

    MaterialGraphValueKind MaterialGraphNodeRegistry::parseValueType( string_view name )
    {
        if ( name == "float" )
            return MaterialGraphValueKind::Float;
        if ( name == "float2" )
            return MaterialGraphValueKind::Float2;
        if ( name == "float3" )
            return MaterialGraphValueKind::Float3;
        if ( name == "float4" )
            return MaterialGraphValueKind::Float4;
        if ( name == "any" )
            return MaterialGraphValueKind::Any;
        if ( name == "string" )
            return MaterialGraphValueKind::String;
        return MaterialGraphValueKind::Invalid;
    }

    const utf8* MaterialGraphNodeRegistry::getHLSLTypeName( MaterialGraphValueKind type )
    {
        switch ( type )
        {
            case MaterialGraphValueKind::Float:
                return "float";
            case MaterialGraphValueKind::Float2:
                return "float2";
            case MaterialGraphValueKind::Float3:
                return "float3";
            case MaterialGraphValueKind::Float4:
                return "float4";
            case MaterialGraphValueKind::Any:
            case MaterialGraphValueKind::String:
            case MaterialGraphValueKind::Invalid:
                break;
        }
        return "";
    }
} // namespace sw
