#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"

namespace sw
{
    // 검사는 선언 파일의 모양(모르는 칸 · 판 · 겹친 이름)까지다. 식의 뜻은 종류를 지어야 알 수 있어 `MaterialGraphNodeLibrary::addTypes` 가 본다.
    SW_ASSET_TYPE( MaterialGraphNodeLibrary, MaterialGraphNodeLibraryDef::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<MaterialGraphNodeLibraryDef>() ) );

    namespace
    {
        struct MaterialGraphNodeLibraryInternal
        {
            /** @brief 식 · 기본값 글이 생성물의 한 줄(`const T n = 식;`)을 깨지 않는지 봅니다. 엔진 등록은 단위 테스트가 모두 펼쳐 보고, 팩 선언은 읽을 때 여기서 거른다. */
            [[nodiscard]] static bool isSafeExpression( string_view expression )
            {
                return expression.find_first_of( ";{}#\n\r" ) == string_view::npos && expression.find( "//" ) == string_view::npos && expression.find( "/*" ) == string_view::npos;
            }

            /** @brief 종류 @p type 의 식 · 기본값 가운데 줄을 깨는 것이 있으면 true 입니다. */
            [[nodiscard]] static bool hasUnsafeExpression( const MaterialGraphNodeType& type )
            {
                for ( uint32 index = 0; index < type.getInputCount(); ++index )
                {
                    if ( isSafeExpression( type.getInput( index )._default ) == false )
                        return true;
                }
                for ( uint32 index = 0; index < type.getOutputCount(); ++index )
                {
                    if ( isSafeExpression( type.getOutput( index )._expression ) == false )
                        return true;
                }
                for ( uint32 index = 0; index < type.getSettingCount(); ++index )
                {
                    if ( isSafeExpression( type.getSetting( index )._default ) == false )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    /** @brief 선언 하나와 그 글을 가리키는 종류입니다. 종류가 선언보다 먼저 사라져야 해 선언을 앞에 둔다. */
    struct MaterialGraphNodeLibrary::Entry
    {
        MaterialGraphNodeTypeDef          _decl;
        string                            _source;
        unique_ptr<MaterialGraphNodeType> _pType;
    };

    void MaterialGraphNodeLibraryDef::validate( ValidationContext& context ) const
    {
        if ( _formatVersion != kAssetType._formatVersion )
            context.addError( "MaterialGraph.WrongVersion", "formatVersion %# is not the current %#", _formatVersion, kAssetType._formatVersion );
        // 한 파일 안의 같은 이름은 `addTypes` 도 거절하지만, 카탈로그 편집기의 검사는 읽기만 하므로 여기서도 본다.
        for ( size_t typeIndex = 0; typeIndex < _listType.size(); ++typeIndex )
        {
            for ( size_t otherIndex = 0; otherIndex < typeIndex; ++otherIndex )
            {
                if ( StringUtil::equals( _listType[typeIndex]._name, _listType[otherIndex]._name, TextCase::IgnoreCase ) )
                {
                    context.addError( "MaterialGraph.TypeRepeated", "node type '%#' is declared twice", _listType[typeIndex]._name );
                    break;
                }
            }
        }
    }

    MaterialGraphNodeLibrary::MaterialGraphNodeLibrary()
        : _listEntry{}
    {
    }

    MaterialGraphNodeLibrary::~MaterialGraphNodeLibrary() = default;

    bool MaterialGraphNodeLibrary::loadFiles( const vector<string>& listAssetID )
    {
        _listEntry.clear(); // 다시 읽기 — 고친 선언 파일을 본다
        bool bAllLoaded = true;
        for ( const string& assetID : listAssetID )
        {
            bAllLoaded = loadFile( assetID ) && bAllLoaded;
        }
        return bAllLoaded;
    }

    bool MaterialGraphNodeLibrary::loadFile( string_view assetID )
    {
        MaterialGraphNodeLibraryDef def;
        if ( def.loadFromAsset( AssetID{ assetID } ) == false )
            return false; // 읽기가 까닭을 남겼다
        return addTypes( def, assetID );
    }

    bool MaterialGraphNodeLibrary::addTypes( const MaterialGraphNodeLibraryDef& def, string_view sourceID )
    {
        using Internal = MaterialGraphNodeLibraryInternal;
        bool bAllAdded = true;
        for ( const MaterialGraphNodeTypeDef& decl : def._listType )
        {
            unique_ptr<Entry> pEntry               = make_unique<Entry>();
            pEntry->_decl                          = decl;
            pEntry->_source                        = string{ sourceID };
            const MaterialGraphNodeTypeDef& stored = pEntry->_decl;
            pEntry->_pType                         = make_unique<MaterialGraphNodeType>( stored._name.c_str(), stored._category.c_str(), stored._inputs.c_str(), stored._outputs.c_str(), stored._settings.c_str(), "",
                                                                                         MaterialGraphNodeRole::Snippet, stored._include.isSet() ? stored._include.c_str() : "", pEntry->_source.c_str() );
            const utf8* pProblem                   = pEntry->_pType->findProblem();
            if ( pProblem == nullptr && find( decl._name ) != nullptr )
                pProblem = "the type name is already taken by the engine or by another pack file";
            if ( pProblem == nullptr && StringUtil::isIdentifier( decl._name ) == false )
                pProblem = "the type name is not an identifier";
            if ( pProblem == nullptr && pEntry->_pType->getOutputCount() == 0 )
                pProblem = "the type has no output";
            if ( pProblem == nullptr && Internal::hasUnsafeExpression( *pEntry->_pType ) )
                pProblem = "an expression or default holds ';', '{', '}', '#', a comment or a line break - put helper functions in the _include file";
            if ( pProblem != nullptr )
            {
                SW_LOG_ERROR_ID( "MaterialGraph.PackTypeRejected", "%#: node type '%#' is rejected: %#", sourceID, decl._name, pProblem );
                bAllAdded = false;
                continue;
            }
            _listEntry.push_back( std::move( pEntry ) );
        }
        return bAllAdded;
    }

    const MaterialGraphNodeType* MaterialGraphNodeLibrary::find( string_view name ) const
    {
        const MaterialGraphNodeType* const pEngineType = MaterialGraphNodeRegistry::find( name );
        if ( pEngineType != nullptr )
            return pEngineType;
        for ( const unique_ptr<Entry>& pEntry : _listEntry )
        {
            if ( pEntry->_decl._name == name )
                return pEntry->_pType.get();
        }
        return nullptr;
    }

    void MaterialGraphNodeLibrary::collectTypes( vector<const MaterialGraphNodeType*>& outListType ) const
    {
        outListType.clear();
        for ( const MaterialGraphNodeType* pType : MaterialGraphNodeType::getEntries().getItems() )
        {
            outListType.push_back( pType );
        }
        for ( const unique_ptr<Entry>& pEntry : _listEntry )
        {
            outListType.push_back( pEntry->_pType.get() );
        }
    }
} // namespace sw
