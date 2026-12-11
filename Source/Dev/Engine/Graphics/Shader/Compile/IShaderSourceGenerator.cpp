#include "pch.h"

#include "Dev/Engine/Graphics/Shader/Compile/IShaderSourceGenerator.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_LOCKED_REGISTRATION_LIST( IShaderSourceGenerator::getEntries, const IShaderSourceGenerator, "ShaderSourceGenerator", RegistrationOrder::ByOrderThenName, true )

    bool IShaderSourceGenerator::refreshAllRegistered( const AssetPaths& assetPaths, const AbsolutePath& contentRoot, uint32& outWrittenCount )
    {
        const vector<const IShaderSourceGenerator*> listGenerator = getEntries().withLock( []( const RegistrationList<const IShaderSourceGenerator>& list )
        { return list.getItems(); } );
        return refreshGenerators( listGenerator, assetPaths, contentRoot, outWrittenCount );
    }

    bool IShaderSourceGenerator::refreshGenerators( const vector<const IShaderSourceGenerator*>& listGenerator, const AssetPaths& assetPaths, const AbsolutePath& contentRoot,
                                                    uint32& outWrittenCount )
    {
        if ( listGenerator.empty() )
        {
            // 생성기가 하나도 없다 — 생성물(머티리얼 그래프의 셰이더)을 맞추지 못한 채 낡은 것으로 굽게 된다. 생성기를 든 개발 모듈이 빠진 링크다.
            SW_LOG_ERROR_ID( "ShaderCooker.NoSourceGenerator", "No shader source generator is registered - generated shaders (material graphs) would be cooked stale" );
            return false;
        }
        bool bAllRefreshed = true;
        for ( const IShaderSourceGenerator* pGenerator : listGenerator )
        {
            if ( pGenerator->refreshAll( assetPaths, contentRoot, outWrittenCount ) )
                continue;
            SW_LOG_ERROR_ID( "ShaderCooker.SourceGeneratorFailed", "Shader source generator '%#' failed - its generated shaders would be stale", pGenerator->getName() );
            bAllRefreshed = false;
        }
        return bAllRefreshed;
    }
} // namespace sw
