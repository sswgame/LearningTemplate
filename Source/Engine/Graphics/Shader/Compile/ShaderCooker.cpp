#include "pch.h"

#include "Engine/Graphics/Shader/Compile/ShaderCooker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Config/RHIBackend.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/ContentHash.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingValidatorIssue.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "sw/config/CookContract.gen.h"

namespace sw
{
    namespace
    {
        struct ShaderCookerInternal
        {
            static constexpr uint32 kPermutationHashHexDigits = 16; ///< 바이너리 이름에 적는 퍼뮤테이션 해시 자릿수 — 64 비트를 다 적는다
            /** @brief 백엔드 하나의 셰이더 타깃과 바이너리 폴더입니다. 쿠킹 테이블(`SW_RHI_BACKEND_TABLE`)의 항목마다 하나입니다. */
            struct BackendFolder
            {
                string_view _folder;
                RHIBackend  _format;
            };

            static constexpr BackendFolder kArrBackendFolder[] = {
#define SW_SHADER_COOKER_BACKEND_ROW( Backend, ShaderFolder, Argument, CommandLineName, ... ) { ShaderFolder, RHIBackend::Backend },
                SW_RHI_BACKEND_TABLE( SW_SHADER_COOKER_BACKEND_ROW )
#undef SW_SHADER_COOKER_BACKEND_ROW
            };
            static_assert( SW_COUNT_OF( kArrBackendFolder ) == static_cast<size_t>( RHIBackend::Count ),
                           "Config/Engine/CookContract.json needs one rhi_backends row per RHIBackend" );

            static string getStemLower( string_view filePath )
            {
                const string fileName{ PathText::getFileNamePart( filePath ) };
                const string stem{ PathText::removeExtension( fileName ) };
                return StringUtil::toLower( stem.c_str() );
            }

            /** @brief 모든 형식이 표에 한 번씩 있는지 - 수만 맞고 한 형식이 두 번이면 다른 형식의 폴더를 찾지 못한다. */
            static constexpr bool isEveryFormatCovered()
            {
                for ( size_t formatIndex = 0; formatIndex < SW_COUNT_OF( kArrBackendFolder ); ++formatIndex )
                {
                    size_t matchCount = 0;
                    for ( const BackendFolder& row : kArrBackendFolder )
                    {
                        if ( static_cast<size_t>( row._format ) == formatIndex )
                            ++matchCount;
                    }
                    if ( matchCount != 1 )
                        return false;
                }
                return true;
            }
        };

    } // namespace
} // namespace sw

namespace sw
{
    string ShaderCooker::getStemLower( string_view filePath )
    {
        return ShaderCookerInternal::getStemLower( filePath );
    }

    uint64 ShaderCooker::computePermutationHash( const vector<string>& listPermutation )
    {
        return computePermutationHash( makeCompileDefines( listPermutation ) );
    }

    vector<ShaderMacroDefine> ShaderCooker::makeCompileDefines( const vector<string>& listPermutation )
    {
        vector<ShaderMacroDefine> listDefine;
        listDefine.reserve( listPermutation.size() );
        for ( const string& permutationDefine : listPermutation )
        {
            if ( permutationDefine.empty() == false )
                listDefine.push_back( ShaderMacroDefine::parse( permutationDefine ) );
        }
        return listDefine;
    }

    vector<string> ShaderCooker::makeCanonicalDefines( const vector<string>& listPermutation )
    {
        // 쿠킹(문자열)과 런타임(ShaderMacroDefine)이 같은 해시를 내도록 문자열도 컴파일러에 갈 이름 · 값으로 먼저 푼다.
        return makeCanonicalDefines( makeCompileDefines( listPermutation ) );
    }

    uint64 ShaderCooker::computePermutationHash( const vector<ShaderMacroDefine>& listDefine )
    {
        const vector<string> listSorted = makeCanonicalDefines( listDefine );
        if ( listSorted.empty() )
            return 0;

        Hasher hasher;
        hasher.addEach( listSorted, TextCase::Exact );
        return hasher.finish();
    }

    vector<string> ShaderCooker::makeCanonicalDefines( const vector<ShaderMacroDefine>& listDefine )
    {
        // 컴파일러에 넘기는 이름 · 값을 그대로 적는다. 여기서 값을 따로 고치면 다른 바이트코드가 같은 키를 쓴다(빈 값은 `ShaderMacroDefine::parse` 가 1 로 맞춘다).
        vector<string> listCanonical;
        listCanonical.reserve( listDefine.size() );
        for ( const ShaderMacroDefine& define : listDefine )
        {
            if ( define._name.empty() )
                continue;
            StringBuilder<constant::buffer::kMax128> defineBuilder;
            defineBuilder.appendFormat( "%#=%#", define._name, define._value );
            listCanonical.push_back( string( defineBuilder.view() ) );
        }
        VectorUtil::sort( listCanonical );
        return listCanonical;
    }

    string ShaderCooker::computeBinaryFileName( string_view stemLower, ShaderStage stage,
                                                string_view entryPoint, uint64 permutationHash, string_view ext )
    {
        const string_view stageTag          = ShaderStageInfo::find( stage )._pTag;
        const string_view defaultEntryPoint = ShaderStageInfo::find( stage )._pEntryPoint;
        const bool        bStdEntry         = entryPoint.empty() || StringUtil::equals( entryPoint, defaultEntryPoint );

        StringBuilder<constant::buffer::kMax128> basePart;
        basePart.append( stemLower );
        basePart.append( '_' );
        if ( bStdEntry )
            basePart.append( stageTag );
        else
            basePart.append( StringUtil::toLower( entryPoint ) );

        // 해시 64 비트를 다 적는다(16 자리) — 32 비트로 자르면 같은 (폴더, 스템, 스테이지) 안의 변형끼리 이름이 겹칠 확률이 올라가고, 겹치면 틀린 셰이더가 조용히 실린다.
        if ( permutationHash != 0 )
            basePart.appendFormat( "_%#", Fmt( permutationHash, Format( ShaderCookerInternal::kPermutationHashHexDigits, Format::Padding::Zero ).hex() ) );

        basePart.append( ext );
        return string( basePart.view() );
    }

    vector<ShaderBinaryNameCollision> ShaderCooker::findBinaryNameCollisions( const vector<ShaderCookRequest>& listRequest )
    {
        // 키 = (소문자 셰이더 경로, 확장자 없는 바이너리 이름). 같은 키에 정본 define 이 다르면 한 파일을 두 변형이 덮는다.
        struct Claim
        {
            size_t         _requestIndex;
            vector<string> _listCanonical;
        };
        unordered_map<string, Claim>      mapClaim;
        vector<ShaderBinaryNameCollision> listCollision;
        for ( size_t index = 0; index < listRequest.size(); ++index )
        {
            const ShaderCookRequest&                 request  = listRequest[index];
            const string                             fileName = computeBinaryFileName( getStemLower( request._shaderPath ), request._stage, request._entryPoint, request._permutationHash, string_view{} );
            StringBuilder<constant::buffer::kMax256> keyBuilder;
            keyBuilder.append( StringUtil::toLower( PathText::normalizeSeparators( request._shaderPath ) ) ).append( '\n' ).append( fileName );
            string         key           = string( keyBuilder.view() );
            vector<string> listCanonical = makeCanonicalDefines( request._listPermutation );
            const auto     foundIt       = mapClaim.find( key );
            if ( foundIt == mapClaim.end() )
            {
                mapClaim.emplace( std::move( key ), Claim{ index, std::move( listCanonical ) } );
                continue;
            }
            if ( ( foundIt->second._listCanonical == listCanonical ) == false )
                listCollision.push_back( ShaderBinaryNameCollision{ foundIt->second._requestIndex, index, fileName } );
        }
        return listCollision;
    }

    string_view ShaderCooker::getSubfolderForFormat( RHIBackend format )
    {
        static_assert( ShaderCookerInternal::isEveryFormatCovered(), "Config/Engine/CookContract.json needs exactly one rhi_backends row per RHIBackend" );
        // 표는 모든 형식을 한 번씩 담는다(위 검사) — 못 찾는 값은 `Count` 이거나 범위 밖이라 기본 백엔드 폴더로 물러나지 않고 멈춘다.
        for ( const ShaderCookerInternal::BackendFolder& row : ShaderCookerInternal::kArrBackendFolder )
        {
            if ( row._format == format )
                return row._folder;
        }
        reportFatalError( "ShaderCooker::getSubfolderForFormat: unknown shader target format %#", static_cast<uint32>( format ) );
    }

    string_view ShaderCooker::getExtensionForFormat( RHIBackend format )
    {
        const ShaderTargetFormatInfo* const pInfo = ShaderTargetFormatTable::find( format );
        if ( pInfo != nullptr )
            return pInfo->_pExtension;
        reportFatalError( "ShaderCooker::getExtensionForFormat: unknown shader target format %#", static_cast<uint32>( format ) );
    }

    RHIBackend ShaderCooker::getFormatForSubfolder( string_view subfolder )
    {
        if ( subfolder.empty() )
            return RHIBackend::Count;
        for ( const ShaderCookerInternal::BackendFolder& row : ShaderCookerInternal::kArrBackendFolder )
        {
            if ( row._folder == subfolder )
                return row._format;
        }
        return RHIBackend::Count;
    }

    ShaderCompileDesc ShaderCooker::makeCompileDesc( const ShaderSourceID& source, string_view entryPoint, ShaderStage stage, RHIBackend targetFormat,
                                                     const ShaderEnginePolicy& enginePolicy, const vector<string>& listPermutation )
    {
        ShaderCompileDesc desc{};
        desc._source       = source;
        desc._entryPoint   = entryPoint;
        desc._stage        = stage;
        desc._targetFormat = targetFormat;
        desc._enginePolicy = enginePolicy;
        desc._listDefine   = makeCompileDefines( listPermutation );
        return desc;
    }

    bool ShaderCooker::writeBinary( const ShaderCompileDesc& desc, const ShaderCompileResult& compileResult, const AbsolutePath& outputPath, bool& outWritten )
    {
        outWritten = false;
        if ( compileResult._bSuccess == false || compileResult._bytecode.empty() )
        {
            SW_LOG_WARNING_ID( "ShaderCooker.FailedCompileShader", "Failed to compile shader '%#' [%#] for %#: %#", desc._source.c_str(), desc._entryPoint, getSubfolderForFormat( desc._targetFormat ),
                               compileResult._errorMessage.c_str() );
            return false;
        }

        // 무변경 재쿠킹이 파일을 건드리지 않는다 — 내용 해시는 도장(크기 · 시각)이 그대로면 파일을 다시 읽지 않는다.
        const expected<uint64> existingHash = FileUtil::isRegularFile( outputPath ) ? ContentHash::computeFile( outputPath ) : expected<uint64>{ uint64{ 0 } };
        if ( existingHash.has_value() && *existingHash == compileResult._record._outputHash ) // 읽지 못한 옛 파일은 다시 쓴다
            return true;
        if ( FileUtil::writeFile( outputPath, compileResult._bytecode.data(), compileResult._bytecode.size() ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderCooker.FailedWriteCookedBytecode", "Failed to write cooked bytecode to %#", outputPath.str() );
            return false;
        }
        SW_LOG_INFO_ID( "ShaderCooker.CookedShaderUBytes", "Cooked shader '%#' [%#] -> '%#' (%# bytes)", desc._source.c_str(), desc._entryPoint, outputPath.str(),
                        static_cast<uint64>( compileResult._bytecode.size() ) );
        outWritten = true;
        return true;
    }
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( ShaderBinary, ShaderCooker::kAssetType );
} // namespace sw
