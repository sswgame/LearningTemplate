#include "pch.h"

#include "Dev/Tools/Cook/ShaderCookRequest.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/PathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"

namespace sw
{
    namespace
    {
        /** @brief 퍼뮤테이션 글 목록을 컴파일러에 넘길 매크로로 풉니다. 런타임의 바이너리 이름(`ShaderCooker::computePermutationHash`)과 같은 풀이(`ShaderMacroDefine::parse`)를 거친다. */
        vector<ShaderMacroDefine> makeDefines( const vector<string>& listPermutation )
        {
            vector<ShaderMacroDefine> listDefine;
            listDefine.reserve( listPermutation.size() );
            ShaderMacroDefine::appendParsed( listPermutation, listDefine );
            return listDefine;
        }
    } // namespace

    bool ShaderCookRequest::canCreatePipeline( RHIBackend backend ) const
    {
        const RHIBackendInfo* const pInfo = RHIBackendInfoTable::find( backend );
        if ( pInfo == nullptr )
            return false;
        const RHICapabilities& caps   = pInfo->_capabilities;
        const ShaderStageFlag  stages = ShaderStageInfo::toFlag( _stage ) | _pipelineStages;
        if ( EnumUtil::hasAnyFlag( stages, ShaderStageFlag::Geometry ) && caps._bGeometryStage == SW_FALSE )
            return false;
        const bool bTessellation = EnumUtil::hasAnyFlag( stages, ShaderStageFlag::Hull ) || EnumUtil::hasAnyFlag( stages, ShaderStageFlag::Domain );
        if ( bTessellation && caps._bTessellationStages == SW_FALSE )
            return false;
        return _bMaterialTessellation == SW_FALSE || caps._bMaterialTessellation != SW_FALSE;
    }

    ShaderCompileDesc ShaderCookRequest::makeCompileDesc( RHIBackend targetFormat, const ShaderEnginePolicy& enginePolicy ) const
    {
        ShaderCompileDesc desc{};
        desc._source       = ShaderSourceID{ _shaderPath };
        desc._entryPoint   = _entryPoint;
        desc._stage        = _stage;
        desc._targetFormat = targetFormat;
        desc._enginePolicy = enginePolicy;
        desc._listDefine   = makeDefines( _listPermutation );
        return desc;
    }

    vector<ShaderCookRequest::BinaryNameCollision> ShaderCookRequest::findBinaryNameCollisions( const vector<ShaderCookRequest>& listRequest )
    {
        // 키 = (소문자 셰이더 경로, 확장자 없는 바이너리 이름). 같은 키에 정본 define 이 다르면 한 파일을 두 변형이 덮는다.
        struct Claim
        {
            size_t         _requestIndex;
            vector<string> _listCanonical;
        };
        unordered_map<string, Claim> mapClaim;
        vector<BinaryNameCollision>  listCollision;
        for ( size_t index = 0; index < listRequest.size(); ++index )
        {
            const ShaderCookRequest&                 request  = listRequest[index];
            const string                             fileName = ShaderCooker::computeBinaryFileName( ShaderSourceID{ request._shaderPath }.getStemLower(), request._stage, request._entryPoint, request._permutationHash, string_view{} );
            StringBuilder<constant::buffer::kMax256> keyBuilder;
            keyBuilder.append( PathUtil::normalizePath( request._shaderPath ).view() ).append( '\n' ).append( fileName );
            string         key           = keyBuilder.toString();
            vector<string> listCanonical = ShaderCooker::makeCanonicalDefines( makeDefines( request._listPermutation ) );
            const auto     foundIt       = mapClaim.find( key );
            if ( foundIt == mapClaim.end() )
            {
                mapClaim.emplace( std::move( key ), Claim{ index, std::move( listCanonical ) } );
                continue;
            }
            if ( ( foundIt->second._listCanonical == listCanonical ) == false )
                listCollision.push_back( BinaryNameCollision{ foundIt->second._requestIndex, index, fileName } );
        }
        return listCollision;
    }
} // namespace sw
