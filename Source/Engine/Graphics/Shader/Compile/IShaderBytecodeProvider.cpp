#include "pch.h"

#include "Engine/Graphics/Shader/Compile/IShaderBytecodeProvider.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/File/ByteRange.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/ContentHash.h"
#include "Engine/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompileClaims.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompileSession.h"
#include "Engine/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"

namespace sw
{
    namespace
    {
        struct ShaderBytecodeProviderInternal
        {
            /** @brief 쿠커가 쓰는 파일 이름 그대로입니다(스템, 스테이지, 진입점, 퍼뮤테이션 해시). 규칙은 한 곳(ShaderCooker)뿐입니다. */
            static string makeBinaryFileName( const ShaderCompileDesc& desc )
            {
                return ShaderCooker::computeBinaryFileName( desc._source.getStemLower(), desc._stage, desc._entryPoint,
                                                            ShaderCooker::computePermutationHash( desc._listDefine ),
                                                            ShaderCooker::getExtensionForFormat( desc._targetFormat ) );
            }

            /** @brief 실패 결과 하나를 만듭니다. */
            static ShaderCompileResult makeFailure( string errorMessage )
            {
                ShaderCompileResult failedResult{};
                failedResult._bSuccess     = false;
                failedResult._errorMessage = std::move( errorMessage );
                return failedResult;
            }
        };
    } // namespace

    ShaderCompileResult CookedShaderBytecodeProvider::load( const ShaderCompileDesc& desc ) const
    {
        using Internal                                = ShaderBytecodeProviderInternal;
        const optional<ShaderBinaryLocation> location = ShaderBinaryLocation::make( desc._source, desc._targetFormat );
        if ( location.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderCacheSubsystem.ShaderSourceNotInside", "Shader source is not inside a domain 'shaders' folder: '%#'", desc._source.c_str() );
            return Internal::makeFailure( "Shader source is not inside a domain 'shaders' folder" );
        }
        const AssetID precookedID = location->makeFileID( Internal::makeBinaryFileName( desc ) );
        vector<uint8> precookedBytes;
        if ( AssetIO::readBinaryAsset( precookedID, ByteRange::whole(), precookedBytes ) == false || precookedBytes.empty() )
        {
            // 빠진 것은 파일이 아니라 (경로, 스테이지, 진입점, 퍼뮤테이션) 조합이다. 찾던 이름(RHI 폴더 포함) 그대로 적는다.
            SW_LOG_ERROR_ID( "ShaderCacheSubsystem.PrecompiledShaderBinaryNot", "Precompiled shader binary not found in the cooked content: '%#' [%#] — %#", desc._source.c_str(), desc._entryPoint.c_str(), precookedID.c_str() );
            return Internal::makeFailure( "Shader binary missing in the cooked content" );
        }
        SW_LOG_TRACE_ID( "ShaderCacheSubsystem.LoadedCookedShaderBinary", "Loaded cooked shader binary: %# (%# bytes)", precookedID.c_str(), precookedBytes.size() );
        ShaderCompileResult result{};
        result._bytecode = std::move( precookedBytes );
        result._bSuccess = true;
        return result;
    }

    bool CookedShaderBytecodeProvider::isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const
    {
        // 팩은 실행 중 바뀌지 않는다 - 넣은 항목은 늘 맞다(예전에는 소스 경로가 없어 지문이 0 이라 한 번도 맞지 않고 매번 팩을 다시 읽었다).
        (void)result;
        (void)desc;
        return true;
    }

    shared_ptr<const ShaderReflectionData> CookedShaderBytecodeProvider::acquireReflection( ShaderCacheSubsystem& cache, const ShaderCompileDesc& desc ) const
    {
        // 쿠킹 시점에 뽑아 둔 매니페스트만 읽는다. DXIL 리플렉션은 dxcompiler.dll 이 필요해서 실행 중에 하면 컴파일러를 같이 배포해야 한다.
        shared_ptr<const ShaderReflectionData> pReflection = cache.getReflectionManifests().tryGet( desc );
        if ( pReflection != nullptr )
            return pReflection;
        // 빠진 것은 파일이 아니라 (경로 · 스테이지 · 진입점 · 퍼뮤테이션) 조합이다. 쿠커가 쓰는 파일 이름 그대로
        // 적어야 "그 셰이더는 쿠킹했는데?" 로 끝나지 않는다. define 목록까지 붙여 어느 조합인지 바로 보이게 한다.
        const string missingKey = ShaderBytecodeProviderInternal::makeBinaryFileName( desc );
        string       defineList;
        for ( const ShaderMacroDefine& define : desc._listDefine )
        {
            if ( defineList.empty() == false )
                defineList += ' ';
            defineList += define.makeText();
        }
        SW_LOG_ERROR_ID( "ShaderCacheSubsystem.ReflectionManifestNoEntry", "The reflection manifest has no entry for '%#' (%#, define: %#) - the shader must be re-cooked.", desc._source.c_str(), missingKey.c_str(), defineList.c_str() );
        return nullptr;
    }

    LiveShaderBytecodeProvider::LiveShaderBytecodeProvider( bool bDebugCodegen, Duration sessionWindow )
        : _pClaims{ make_unique<ShaderCompileClaims>() }
        , _sessionWindow{ sessionWindow }
        , _sessionMutex{}
        , _pSession{}
        , _sessionAge{}
        , _sessionWriteSerial{ 0 }
        , _reflectionMutex{}
        , _mapReflectionByBytecode{}
        , _bDebugCodegen{ static_cast<uint8>( bDebugCodegen ? SW_TRUE : SW_FALSE ) }
    {
    }

    LiveShaderBytecodeProvider::~LiveShaderBytecodeProvider() = default;

    bool LiveShaderBytecodeProvider::isSessionUsable( uint64 writeSerial ) const
    {
        return _pSession != nullptr && _sessionWriteSerial == writeSerial && _sessionAge.getElapsed() < _sessionWindow;
    }

    shared_ptr<ShaderCompileSession> LiveShaderBytecodeProvider::acquireSession() const
    {
        // 쓰기 횟수는 세션을 짓기 전에 읽는다 — 그 뒤의 쓰기는 다음 호출이 낡음으로 본다.
        const uint64 writeSerial = ContentHash::getWriteSerial();
        {
            ScopedLock<mutex> lock{ _sessionMutex };
            if ( isSessionUsable( writeSerial ) )
                return _pSession;
        }
        // 세션을 짓는 일은 소스 루트를 풀어(실패하면 로그) 잠금 밖에서 한다. 두 스레드가 함께 지으면 먼저 넣은 쪽을 쓴다.
        shared_ptr<ShaderCompileSession> pFresh = sw::make_shared<ShaderCompileSession>( engine::getSubsystem<AssetPaths>() );
        ScopedLock<mutex>                lock{ _sessionMutex };
        if ( isSessionUsable( writeSerial ) )
            return _pSession;
        _pSession           = std::move( pFresh );
        _sessionWriteSerial = writeSerial;
        _sessionAge.restart();
        return _pSession;
    }

    ShaderCompileResult LiveShaderBytecodeProvider::load( const ShaderCompileDesc& desc ) const
    {
        // 컴파일러가 셰이더 DDC(`DerivedDataCache` 의 `Shader` 버킷)를 먼저 본다(언리얼 에디터의 DDC). 코드젠은 기동에서 뜬 진단 정책 사본이 정한다(makeLiveCompileDesc).
        const shared_ptr<ShaderCompileSession> pSession = acquireSession();
        return ShaderCompiler::compileHLSL( ShaderCacheSubsystem::makeLiveCompileDesc( desc, _bDebugCodegen != SW_FALSE ), _pClaims.get(), pSession.get() );
    }

    bool LiveShaderBytecodeProvider::isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const
    {
        const shared_ptr<ShaderCompileSession> pSession = acquireSession();
        return ShaderCompiler::isResultCurrent( result, ShaderCacheSubsystem::makeLiveCompileDesc( desc, _bDebugCodegen != SW_FALSE ), *pSession );
    }

    shared_ptr<const ShaderReflectionData> LiveShaderBytecodeProvider::acquireReflection( ShaderCacheSubsystem& cache, const ShaderCompileDesc& desc ) const
    {
        // 쿠킹된 매니페스트는 읽지 않는다 - 바이트코드를 실행 중에 얻으므로 리플렉션도 그 바이트코드에서 만든다. 쿠킹본과 섞으면 레이아웃과 바이트코드가 어긋난다
        // (바인더가 슬롯을 빼먹어 DX12 가 빈 루트 디스크립터를 읽고 DEVICE_HUNG 으로 죽은 적이 있다).
        const shared_ptr<const ShaderCompileResult> pResult = cache.getOrCompile( desc );
        const ShaderCompileResult&                  result  = *pResult;
        if ( result._bSuccess == false || result._bytecode.empty() )
        {
            SW_LOG_WARNING_ID( "ShaderCacheSubsystem.RuntimeShaderReflectionFailed", "Runtime shader reflection failed: '%#' (%#)", desc._source.c_str(), result._errorMessage.c_str() );
            return nullptr;
        }
        // 같은 바이트코드는 한 번만 리플렉션한다(머티리얼 여럿이 같은 셰이더 · 변형을 쓴다). 해시가 없는 결과는 기억하지 않는다.
        const uint64 bytecodeHash = result._record._outputHash;
        if ( bytecodeHash != 0 )
        {
            ScopedLock<mutex> lock{ _reflectionMutex };
            const auto        iter = _mapReflectionByBytecode.find( bytecodeHash );
            if ( iter != _mapReflectionByBytecode.end() )
                return iter->second;
        }
        expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( result._bytecode, desc._targetFormat );
        if ( reflected.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderCacheSubsystem.RuntimeShaderReflectionUnreadable", "Runtime shader reflection could not read '%#': %#", desc._source.c_str(), reflected.error() );
            return nullptr;
        }
        shared_ptr<const ShaderReflectionData> pReflection = sw::make_shared<const ShaderReflectionData>( std::move( *reflected ) );
        if ( bytecodeHash != 0 )
        {
            // 두 스레드가 같은 바이트코드를 함께 리플렉션했으면 먼저 넣은 한 벌을 모두가 쓴다.
            ScopedLock<mutex> lock{ _reflectionMutex };
            return _mapReflectionByBytecode.emplace( bytecodeHash, std::move( pReflection ) ).first->second;
        }
        return pReflection;
    }
} // namespace sw
