#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"

namespace sw
{
    namespace
    {
        struct MaterialGraphNodeRegistryInternal
        {
            /** @brief 값 형식 철자 한 줄입니다. 철자 → 형식(`parseValueType`)과 형식 → HLSL 철자(`getHLSLTypeName`)가 이 표 하나를 읽는다. */
            struct ValueTypeRow
            {
                MaterialGraphValueKind _kind;
                string_view            _name; ///< 글자 리터럴이라 끝에 `\0` 이 있다
            };
            static constexpr ValueTypeRow kValueTypeTable[]{
                { MaterialGraphValueKind::Float,  "float"},
                {MaterialGraphValueKind::Float2, "float2"},
                {MaterialGraphValueKind::Float3, "float3"},
                {MaterialGraphValueKind::Float4, "float4"},
                {   MaterialGraphValueKind::Any,    "any"},
                {MaterialGraphValueKind::String, "string"},
                { MaterialGraphValueKind::Asset,  "asset"},
            };
            /** @brief 표의 앞 넷(`float` ~ `float4`)만 HLSL 형이다. `any` · `string` · `asset` 은 그래프 안의 형식이라 HLSL 철자가 없다. */
            static constexpr size_t kHLSLTypeRowCount = 4;

            /** @brief 정점 단계 입력 표입니다. 노드 식이 `context._user.<칸>` 을 읽으면 컴파일러가 그 보간 칸과 정점 식을 생성물에 적는다. 표 차례가 시맨틱 차례다. */
            static constexpr MaterialGraphVaryingInfo kArrVarying[] = {
                {"_objectPosition", "nointerpolation float3", "context._instance._world[3].xyz"}, // 행 벡터 규약이라 넷째 행이 이동이다
                { "_localPosition",                 "float3",          "context._localPosition"}, // 모프 · 스킨이 끝난 로컬 위치
                {   "_localNormal",                 "float3",            "context._localNormal"},
            };
            static_assert( SW_COUNT_OF( kArrVarying ) <= MaterialGraphNodeRegistry::kMaxVarying, "material graph varyings exceed TEXCOORD8..TEXCOORD14" );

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
                string_view declaration;
                if ( StringUtil::trySplitOnce( entry, ':', outName, declaration ) == false || outName.empty() )
                    return false;
                if ( StringUtil::trySplitOnce( declaration, '=', outType, outRest ) == false )
                {
                    outType = declaration;
                    outRest = string_view{};
                }
                return true;
            }
        };
    } // namespace

    SW_DEFINE_REGISTRATION_LIST( MaterialGraphNodeKind::getEntries, const MaterialGraphNodeKind, "MaterialGraphNodeKinds", RegistrationOrder::Insertion )

    MaterialGraphNodeKind::MaterialGraphNodeKind( const utf8* pName, const utf8* pCategory, const utf8* pInputs, const utf8* pOutputs, const utf8* pSettings, const utf8* pParameter, MaterialGraphNodeRole role,
                                                  const utf8* pInclude, const utf8* pSource, MaterialGraphNodeDomain domain ) noexcept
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
        , _registration{}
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
            if ( MaterialGraphNodeRegistry::parseInputInfo( entry, _arrInput[_inputCount++] ) == false )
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
            _arrOutput[_outputCount++] = MaterialGraphOutputInfo{ name, rest, MaterialGraphNodeRegistry::parseValueType( type ) };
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
            _arrSetting[_settingCount++] = MaterialGraphSettingInfo{ name, rest, MaterialGraphNodeRegistry::parseValueType( type ) };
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
        _registration = NamedEntryRegistry<MaterialGraphNodeKind>::subscribeEntry( this );
        if ( _registration.isActive() == false )
            _pProblem = "the kind name is empty or already registered";
    }

    optional<uint32> MaterialGraphNodeKind::findInputIndex( string_view name ) const
    {
        return VectorUtil::findIndexBy<&MaterialGraphInputInfo::_name, uint32>( span<const MaterialGraphInputInfo>{ _arrInput, _inputCount }, name );
    }

    const MaterialGraphSettingInfo* MaterialGraphNodeKind::findSetting( string_view name ) const
    {
        const span<const MaterialGraphSettingInfo> listSetting{ _arrSetting, _settingCount };
        return VectorUtil::findBy<&MaterialGraphSettingInfo::_name>( listSetting, name );
    }

    span<const MaterialGraphVaryingInfo> MaterialGraphNodeRegistry::getVaryingTable()
    {
        return MaterialGraphNodeRegistryInternal::kArrVarying;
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
            if ( pKind->findProblem() != nullptr )
            {
                string problem{ pKind->getName() };
                problem.append( ": " ).append( pKind->findProblem() );
                outListProblem.push_back( std::move( problem ) );
            }
        }
    }

    bool MaterialGraphNodeRegistry::parseInputInfo( string_view entry, MaterialGraphInputInfo& outPin )
    {
        string_view name;
        string_view type;
        string_view rest;
        if ( MaterialGraphNodeRegistryInternal::splitDeclaration( entry, name, type, rest ) == false )
            return false;
        const bool        bRequired = type.empty() == false && type.back() == '!';
        const string_view plainType = bRequired ? type.substr( 0, type.size() - 1 ) : type;
        outPin                      = MaterialGraphInputInfo{ name, rest, parseValueType( plainType ), bRequired };
        return outPin._type != MaterialGraphValueKind::Invalid;
    }

    MaterialGraphValueKind MaterialGraphNodeRegistry::parseValueType( string_view name )
    {
        for ( const MaterialGraphNodeRegistryInternal::ValueTypeRow& row : MaterialGraphNodeRegistryInternal::kValueTypeTable )
        {
            if ( row._name == name )
                return row._kind;
        }
        return MaterialGraphValueKind::Invalid;
    }

    const utf8* MaterialGraphNodeRegistry::getHLSLTypeName( MaterialGraphValueKind type )
    {
        for ( size_t index = 0; index < MaterialGraphNodeRegistryInternal::kHLSLTypeRowCount; ++index )
        {
            if ( MaterialGraphNodeRegistryInternal::kValueTypeTable[index]._kind == type )
                return MaterialGraphNodeRegistryInternal::kValueTypeTable[index]._name.data();
        }
        return "";
    }
} // namespace sw
