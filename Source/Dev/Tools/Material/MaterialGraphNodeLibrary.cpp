#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetTypeRegistrar.h"

namespace sw
{
    SW_ASSET_TYPE( MaterialGraphNodeLibrary, MaterialGraphNodeLibraryDef::kAssetType );

    namespace
    {
        struct MaterialGraphNodeLibraryInternal
        {
            /** @brief 식 · 기본값 글이 생성물의 한 줄(`const T n = 식;`)을 깨지 않는지 봅니다. 엔진 등록은 단위 테스트가 모두 펼쳐 보고, 팩 선언은 읽을 때 여기서 거른다. */
            [[nodiscard]] static bool isSafeExpression( string_view expression )
            {
                return expression.find_first_of( ";{}#\n\r" ) == string_view::npos && expression.find( "//" ) == string_view::npos && expression.find( "/*" ) == string_view::npos;
            }

            /** @brief 종류 @p kind 의 식 · 기본값 가운데 줄을 깨는 것이 있으면 true 입니다. */
            [[nodiscard]] static bool hasUnsafeExpression( const MaterialGraphNodeKind& kind )
            {
                for ( uint32 index = 0; index < kind.getInputCount(); ++index )
                {
                    if ( isSafeExpression( kind.getInput( index )._default ) == false )
                        return true;
                }
                for ( uint32 index = 0; index < kind.getOutputCount(); ++index )
                {
                    if ( isSafeExpression( kind.getOutput( index )._expression ) == false )
                        return true;
                }
                for ( uint32 index = 0; index < kind.getSettingCount(); ++index )
                {
                    if ( isSafeExpression( kind.getSetting( index )._default ) == false )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    /** @brief 선언 하나와 그 글을 가리키는 등록입니다. 종류가 선언보다 먼저 사라져야 해 선언을 앞에 둔다. */
    struct MaterialGraphNodeLibrary::Entry
    {
        MaterialGraphNodeDecl             _decl;
        string                            _source;
        unique_ptr<MaterialGraphNodeKind> _pKind;
    };

    void MaterialGraphNodeLibraryDef::validate( ValidationContext& context ) const
    {
        if ( _formatVersion != kAssetType._formatVersion )
            context.addError( "MaterialGraph.WrongVersion", "formatVersion %# is not the current %#", _formatVersion, kAssetType._formatVersion );
        // 한 파일 안의 같은 이름은 등록이 가려내지 못한다(`addKinds` 가 같은 파일의 등록은 먼저 읽은 것으로 보고 건넌다). 읽을 때 막는다.
        for ( size_t kindIndex = 0; kindIndex < _listKind.size(); ++kindIndex )
        {
            for ( size_t otherIndex = 0; otherIndex < kindIndex; ++otherIndex )
            {
                if ( StringUtil::equals( _listKind[kindIndex]._name, _listKind[otherIndex]._name, TextCase::IgnoreCase ) )
                {
                    context.addError( "MaterialGraph.KindRepeated", "node kind '%#' is declared twice", _listKind[kindIndex]._name );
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

    bool MaterialGraphNodeLibrary::loadAll( const AbsolutePath& contentRoot )
    {
        _listEntry.clear(); // 다시 읽기 — 고친 선언 파일을 본다
        vector<AbsolutePath> listFile;
        if ( FileUtil::isFolder( contentRoot ) && AssetPaths::collectContentFiles( contentRoot, MaterialGraphNodeLibraryDef::kExtension, listFile ) == false )
            return false;
        bool bAllLoaded = true;
        for ( const AbsolutePath& filePath : listFile )
        {
            string relativePath;
            if ( FileUtil::makeRelativePath( contentRoot, filePath, relativePath ) == false )
            {
                SW_LOG_ERROR_ID( "MaterialGraph.NodeLibraryOutsideContent", "Material graph node library '%#' is not under the content root '%#'", filePath.str(), contentRoot.str() );
                bAllLoaded = false;
                continue;
            }
            bAllLoaded = loadFile( PathText::normalizeSeparators( relativePath ) ) && bAllLoaded;
        }
        return bAllLoaded;
    }

    bool MaterialGraphNodeLibrary::loadFile( string_view assetID )
    {
        MaterialGraphNodeLibraryDef def;
        if ( def.loadFromAsset( AssetID{ assetID } ) == false )
            return false; // 읽기가 까닭을 남겼다
        return addKinds( def, assetID );
    }

    bool MaterialGraphNodeLibrary::addKinds( const MaterialGraphNodeLibraryDef& def, string_view sourceID )
    {
        using Internal = MaterialGraphNodeLibraryInternal;
        bool bAllAdded = true;
        for ( const MaterialGraphNodeDecl& decl : def._listKind )
        {
            // 다른 소유자(편집기 창)가 같은 파일을 먼저 읽었다 — 그 등록을 쓴다.
            // shortcut: 그 사이 파일을 고쳤으면 먼저 읽은 선언이 남고, 먼저 읽은 창을 닫으면 그 종류가 내려간다. 창이 문서를 다시 열 때(loadAll) 새로 읽는다.
            const MaterialGraphNodeKind* pExisting = MaterialGraphNodeRegistry::find( decl._name );
            if ( pExisting != nullptr && pExisting->getSourceFile() == sourceID )
                continue;
            unique_ptr<Entry> pEntry            = make_unique<Entry>();
            pEntry->_decl                       = decl;
            pEntry->_source                     = string{ sourceID };
            const MaterialGraphNodeDecl& stored = pEntry->_decl;
            pEntry->_pKind                      = make_unique<MaterialGraphNodeKind>( stored._name.c_str(), stored._category.c_str(), stored._inputs.c_str(), stored._outputs.c_str(), stored._settings.c_str(), "",
                                                                                      MaterialGraphNodeRole::Snippet, stored._include.c_str(), pEntry->_source.c_str() );
            const utf8* pProblem                = pEntry->_pKind->getProblem();
            if ( pProblem == nullptr && StringUtil::isIdentifier( decl._name ) == false )
                pProblem = "the kind name is not an identifier";
            if ( pProblem == nullptr && pEntry->_pKind->getOutputCount() == 0 )
                pProblem = "the kind has no output";
            if ( pProblem == nullptr && Internal::hasUnsafeExpression( *pEntry->_pKind ) )
                pProblem = "an expression or default holds ';', '{', '}', '#', a comment or a line break - put helper functions in the _include file";
            if ( pProblem != nullptr )
            {
                SW_LOG_ERROR_ID( "MaterialGraph.PackKindRejected", "%#: node kind '%#' is rejected: %#", sourceID, decl._name, pProblem );
                bAllAdded = false;
                continue; // 지우면 등록에서도 내려간다
            }
            _listEntry.push_back( std::move( pEntry ) );
        }
        return bAllAdded;
    }
} // namespace sw
