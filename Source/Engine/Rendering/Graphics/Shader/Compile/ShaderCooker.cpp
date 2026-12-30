#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/System/Config/RHIBackend.h"

namespace sw
{
    uint64 ShaderCooker::computePermutationHash( const vector<string>& listPermutation )
    {
        return computeDefineHash( makeCompileDefines( listPermutation ) );
    }

    vector<ShaderMacroDefine> ShaderCooker::makeCompileDefines( const vector<string>& listPermutation )
    {
        vector<ShaderMacroDefine> listDefine;
        listDefine.reserve( listPermutation.size() );
        ShaderMacroDefine::appendParsed( listPermutation, listDefine );
        return listDefine;
    }

    uint64 ShaderCooker::computeDefineHash( const vector<ShaderMacroDefine>& listDefine )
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
            if ( define._name.empty() == false )
                listCanonical.push_back( define.makeText() );
        }
        VectorUtil::sort( listCanonical );
        return listCanonical;
    }

    string ShaderCooker::computeBinaryFileName( string_view stemLower, ShaderStage stage,
                                                string_view entryPoint, uint64 permutationHash, string_view ext )
    {
        const ShaderStageInfo& stageInfo = ShaderStageInfo::find( stage );
        const bool             bStdEntry = entryPoint.empty() || StringUtil::equals( entryPoint, stageInfo._pEntryPoint );

        StringBuilder<constant::buffer::kMax128> basePart;
        basePart.append( stemLower );
        basePart.append( '_' );
        if ( bStdEntry )
            basePart.append( stageInfo._pTag );
        else
            basePart.append( StringUtil::toLower( entryPoint ) );

        // 해시 64 비트를 다 적는다(16 자리) — 32 비트로 자르면 같은 (폴더, 스템, 스테이지) 안의 변형끼리 이름이 겹칠 확률이 올라가고, 겹치면 틀린 셰이더가 조용히 실린다.
        if ( permutationHash != 0 )
            basePart.appendFormat( "_%016x", permutationHash );

        basePart.append( ext );
        return basePart.toString();
    }

    string ShaderCooker::computeBinaryFileName( const ShaderCompileDesc& desc )
    {
        return computeBinaryFileName( desc._source.getStemLower(), desc._stage, desc._entryPoint, computeDefineHash( desc._listDefine ), getExtensionForFormat( desc._targetFormat ) );
    }

    string_view ShaderCooker::getSubfolderForFormat( RHIBackend format )
    {
        // 표는 열거자마다 한 줄을 열거값 순서로 담는다(`RHIBackendInfoTable::isOrderedByBackend`). 못 찾는 값은 `Count` 이거나 범위 밖이라 기본 백엔드 폴더로 물러나지 않고 멈춘다.
        const RHIBackendInfo* const pInfo = RHIBackendInfoTable::find( format );
        if ( pInfo != nullptr )
            return pInfo->_pShaderFolder;
        FatalFormat::reportFatalError( "ShaderCooker::getSubfolderForFormat: unknown shader target format %#", static_cast<uint32>( format ) );
    }

    string_view ShaderCooker::getExtensionForFormat( RHIBackend format )
    {
        const ShaderTargetFormatTable::Info* const pInfo = ShaderTargetFormatTable::find( format );
        if ( pInfo != nullptr )
            return pInfo->_pExtension;
        FatalFormat::reportFatalError( "ShaderCooker::getExtensionForFormat: unknown shader target format %#", static_cast<uint32>( format ) );
    }

    optional<RHIBackend> ShaderCooker::findFormatForSubfolder( string_view subfolder )
    {
        if ( subfolder.empty() )
            return nullopt;
        for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
        {
            if ( subfolder == string_view{ info._pShaderFolder } )
                return info._backend;
        }
        return nullopt;
    }

    SW_ASSET_TYPE( ShaderBinary, ShaderCooker::kAssetType );
} // namespace sw
