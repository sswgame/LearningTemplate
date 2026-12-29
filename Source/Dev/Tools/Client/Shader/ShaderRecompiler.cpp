#include "pch.h"

#include "Dev/Tools/Client/Shader/ShaderRecompiler.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/Client/Shader/ShaderHotReloadSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderRequestLog.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"

namespace sw
{
    namespace
    {
        struct ShaderRecompilerInternal
        {
            static const ShaderRecompiler* findRecompiler()
            {
                const ShaderHotReloadSubsystem* const pShaderHotReload = engine::EngineScopeUtil::findSubsystem<ShaderHotReloadSubsystem>();
                return pShaderHotReload != nullptr ? pShaderHotReload->findShaderRecompiler() : nullptr;
            }

            /** @brief 감시 값 `Shader.HotReload`: 이 실행에 셰이더 재컴파일기(Ctrl+F8)가 섰으면 1 입니다(`gv_shaderHotReload`, `ShaderHotReloadSubsystem`). 셰이더 리로드 시나리오가 켰는지 확인한다. */
            [[nodiscard]] static bool tryGetHotReloadActive( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = findRecompiler() != nullptr ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Shader.RecompilePassCount` — 끝난 재컴파일 묶음 수입니다. 단축키를 누르기 전 값을 `Store` 하고 달라질 때까지 기다리면 그 묶음이 끝났다. */
            [[nodiscard]] static bool tryGetRecompilePassCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ShaderRecompiler* const pRecompiler = findRecompiler();
                if ( pRecompiler == nullptr )
                    return false;
                outValue = static_cast<float64>( pRecompiler->getCompletedPassCount() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( shaderHotReload, "Shader.HotReload", "1 when this run has the shader hot reload recompiler (Ctrl+F8 - gv_shaderHotReload), else 0",
                         &ShaderRecompilerInternal::tryGetHotReloadActive, Render );
    SW_AUTOMATION_WATCH( shaderRecompilePassCount, "Shader.RecompilePassCount", "Shader recompile passes (Ctrl+F8) that finished in this run",
                         &ShaderRecompilerInternal::tryGetRecompilePassCount, Render );

    ShaderRecompiler::ShaderRecompiler() = default;

    ShaderRecompiler::~ShaderRecompiler()
    {
        shutdown();
    }

    void ShaderRecompiler::initialize()
    {
        _bInitialized.store( true, std::memory_order_release );
    }

    void ShaderRecompiler::queueReloadAll()
    {
        AssetPaths* const           pPaths         = engine::EngineScopeUtil::findSubsystem<AssetPaths>();
        ShaderCacheSubsystem* const pShaderCache   = engine::EngineScopeUtil::findSubsystem<ShaderCacheSubsystem>();
        const bool                  bServicesReady = pPaths != nullptr && pShaderCache != nullptr;
        if ( _bInitialized.load( std::memory_order_acquire ) == false || bServicesReady == false )
            return;

        // 파일 내용 해시 캐시와 경로 캐시를 한 번 버린다("전부 다시 본다" 는 약속). 컴파일 캐시는 항목마다 연 헤더의 내용을 직접 보고 낡음을 아니 이것이 없어도 편집은 반영되지만,
        // 같은 시각 · 같은 크기로 다시 쓴 파일은 내용 해시 캐시가 놓칠 수 있다. 반대로 컴파일 캐시를 통째로 우회하지는 않는다. 그러면 이번
        // 편집과 무관한 셰이더까지 모두 다시 컴파일한다. 항목이 자기 헤더만 보고 거른다.
        ContentHash::clearCache();
        pPaths->clearPathCache(); // 없던 헤더가 생긴 것도 다시 본다(기록의 "없음" 입력)

        // 등록 목록을 따로 두지 않는다. 이 실행에서 실제로 컴파일된 셰이더가 곧 리로드 대상이다
        // (따로 채우는 목록은 채우는 쪽을 빠뜨리면 단축키가 빈 목록을 돈다).
        vector<ShaderCompileDesc> listDesc;
        pShaderCache->collectCompiledDescs( listDesc );
        // 그 뒤에 지운 소스(본문을 고칠 때마다 새 해시 이름을 쓰는 그래프 생성물, 지운 `<Scratch>` 사본)는 뺀다 — 남기면 매번 진 목록에 남는다.
        const optional<ShaderSourceResolver> resolver = ShaderSourceResolver::make( *pPaths );
        if ( resolver.has_value() )
        {
            vector<string> listMissing;
            ShaderRequestLog::removeMissingSources( listDesc, *resolver, listMissing );
        }

        UniqueLock<shared_mutex> lock{ _mutex };
        _listPendingReload = std::move( listDesc );
    }

    vector<ShaderRecompiler::ReloadFailure> ShaderRecompiler::copyLastFailures() const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        return _listLastFailure;
    }

    void ShaderRecompiler::reportPipelineKept( const RHIPipelineStateDesc& desc, string_view label )
    {
        ReloadFailure kept{};
        for ( const string* const pStagePath : { &desc._pixelShaderPath, &desc._computeShaderPath, &desc._vertexShaderPath } )
        {
            if ( pStagePath->empty() == false && VectorUtil::contains( kept._listPipelineShader, *pStagePath ) == false )
                kept._listPipelineShader.push_back( *pStagePath );
        }
        if ( kept._listPipelineShader.empty() )
            return; // 셰이더가 없는 서술은 리로드가 건드리지 않는다
        kept._path = kept._listPipelineShader.front();
        StringBuilder<constant::buffer::kMax256> message; // 알림 글이라 잘려도 된다 — 전체 글은 되돌린 쪽의 오류 로그에 있다
        message.appendFormat( "The pipeline of '%#' could not be rebuilt after the shader reload - the previous pipeline keeps drawing", label );
        kept._errorMessage = message.toString();
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            for ( ReloadFailure& failure : _listLastFailure )
            {
                if ( ShaderBindingLayoutCache::matchesShaderPath( failure._path, kept._path ) == false )
                    continue;
                // 그 파일의 줄이 이미 있다 — 알림 글은 그대로다. 되돌린 줄이면 이 PSO 의 셰이더를 보탠다(어느 것이 바뀌어도 그 줄을 지우게).
                for ( string& stagePath : kept._listPipelineShader )
                {
                    if ( failure._listPipelineShader.empty() == false && VectorUtil::contains( failure._listPipelineShader, stagePath ) == false )
                        failure._listPipelineShader.push_back( std::move( stagePath ) );
                }
                return;
            }
            _listLastFailure.push_back( std::move( kept ) );
        }
        _failureSerial.fetch_add( 1, std::memory_order_release ); // 목록을 바꾼 뒤다 — 번호가 바뀐 것을 본 쪽이 이 줄을 읽는다
    }

    void ShaderRecompiler::removeRetriedPipelines( vector<ReloadFailure>& inoutListFailure, const vector<string>& listChangedPath )
    {
        VectorUtil::removeIf( inoutListFailure, [&listChangedPath]( const ReloadFailure& failure )
        {
            return ContainerUtil::containsIf( failure._listPipelineShader, [&listChangedPath]( const string& stagePath )
            {
                return ContainerUtil::containsIf( listChangedPath, [&stagePath]( const string& changedPath )
                { return ShaderBindingLayoutCache::matchesShaderPath( stagePath, changedPath ); } );
            } );
        } );
    }

    vector<ShaderRecompiler::ReloadFailure> ShaderRecompiler::mergeBatchFailures( vector<ReloadFailure> listCompileFailure, vector<ReloadFailure> listPrevious )
    {
        const size_t compileFailureCount = listCompileFailure.size();
        for ( ReloadFailure& previous : listPrevious )
        {
            if ( previous._listPipelineShader.empty() )
                continue;
            bool bCompileFailed = false;
            for ( size_t index = 0; index < compileFailureCount; ++index )
            {
                bCompileFailed = bCompileFailed || ShaderBindingLayoutCache::matchesShaderPath( listCompileFailure[index]._path, previous._path );
            }
            if ( bCompileFailed == false )
                listCompileFailure.push_back( std::move( previous ) );
        }
        return listCompileFailure;
    }

    void ShaderRecompiler::update()
    {
        if ( _bInitialized.load( std::memory_order_acquire ) == false )
            return;

        vector<ShaderCompileDesc> listToCompile;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            if ( _listPendingReload.empty() )
                return;
            listToCompile = std::move( _listPendingReload );
            _listPendingReload.clear();
        }

        const Stopwatch               stopwatch;
        ShaderCacheSubsystem&         shaderCache = engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>();
        const ShaderCompileKey* const pKey        = shaderCache.findEditCompileKey();
        if ( pKey == nullptr )
        {
            SW_LOG_ERROR_ID( "ShaderRecompiler.CompileNotAllowed", "Shader reload was requested in a scenario that does not declare compilesShaders=\"true\" - nothing was compiled" );
            return;
        }
        vector<string>                                 listChangedPath;
        uint32                                         changed  = 0;
        uint32                                         failed   = 0;
        HotReloadTrackerSubsystem* const               pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>();
        vector<HotReloadTrackerSubsystem::BatchResult> listReloadResult; // 변형마다의 결과 — 묶음 끝에 파일마다 한 번 적는다(`HotReloadTrackerSubsystem::recordBatch`)
        listReloadResult.reserve( listToCompile.size() );
        // 셰이더 DDC 는 켜 둔 채로 돈다. 소스가 안 바뀐 셰이더는 컴파일러 안에서 DDC 에 맞아 컴파일러를
        // 타지 않는다. DDC 항목은 소스와 자기가 연 헤더의 내용(의존 기록)을 보므로, 바뀐 헤더를
        // 연 셰이더만 실제로 다시 컴파일된다. 한 번에 묶어 워커에서 컴파일한다 — 공용 헤더를 고치면 수백 개가 낡아, 하나씩 하면 게임 스레드가 그 합만큼 멈춘다.
        // 캐시의 실시간 컴파일과 같은 요청으로 컴파일한다(진단 정책의 디버그 코드젠). 요청 그대로 컴파일하면 리로드한
        // 셰이더만 디버그 정보를 잃는다.
        // 엔진 설정 값은 지금 캐시의 사본으로 싣는다 — 모은 요청에는 그 항목을 넣을 때의 사본이 실려 있다.
        vector<ShaderCompileDesc> listLiveDesc;
        listLiveDesc.reserve( listToCompile.size() );
        for ( const ShaderCompileDesc& desc : listToCompile )
        {
            listLiveDesc.push_back( ShaderCacheSubsystem::makeLiveCompileDesc( desc, shaderCache.isRuntimeDebugCodegen() ) );
            listLiveDesc.back()._enginePolicy = shaderCache.findEnginePolicy();
        }
        const vector<ShaderCompileResult> listResult = ShaderCompiler::compileBatch( *pKey, listLiveDesc, ShaderRecordScope::Request );
        vector<ReloadFailure>             listFailure;
        for ( size_t index = 0; index < listToCompile.size(); ++index )
        {
            const ShaderCompileDesc&   desc      = listToCompile[index];
            const ShaderCompileResult& newResult = listResult[index];
            if ( newResult._bSuccess == false )
            {
                ++failed;
                const bool bPathListed = ContainerUtil::containsIf( listFailure, [&desc]( const ReloadFailure& failure )
                { return failure._path == desc._source.str(); } );
                if ( bPathListed == false )
                    listFailure.push_back( ReloadFailure{ desc._source.str(), newResult._errorMessage } );
                listReloadResult.push_back( HotReloadTrackerSubsystem::BatchResult{ desc._source.str(), newResult._errorMessage, ChangeResult::Failed } );
                SW_LOG_ERROR_ID( "ShaderRecompiler.ShaderReloadFailedEntry", "Shader reload failed for %# (Entry: %#):\n%#",
                                 desc._source.c_str(), desc._entryPoint.c_str(), newResult._errorMessage.c_str() );
                continue;
            }

            // 바이트가 같으면 "갱신" 으로 세지 않는다. 세면 재컴파일 콜백이 불리고, 바뀌지 않은
            // 셰이더의 PSO 까지 다시 만들게 된다. 견줄 바이트는 이 실행이 쓰는 메모리 캐시 항목이다.
            vector<uint8> previousBytecode;
            const bool    bBytesChanged = shaderCache.tryGetCachedBytecode( desc, previousBytecode ) == false || previousBytecode != newResult._bytecode;
            if ( bBytesChanged == false )
            {
                listReloadResult.push_back( HotReloadTrackerSubsystem::BatchResult{ desc._source.str(), {}, ChangeResult::Unchanged } );
                continue;
            }

            // 바뀐 항목만 새 바이트로 바꾼다 — 캐시를 통째로 비우면 이번 묶음에서 깨진 셰이더의 마지막 성공 판까지 사라진다(`ShaderCacheSubsystem::replaceCompiled`).
            if ( shaderCache.replaceCompiled( desc, newResult ) == false )
            {
                ++failed;
                listReloadResult.push_back( HotReloadTrackerSubsystem::BatchResult{ desc._source.str(), "the shader cache did not take the new bytecode", ChangeResult::Failed } );
                continue;
            }
            ++changed;
            listReloadResult.push_back( HotReloadTrackerSubsystem::BatchResult{ desc._source.str(), {}, ChangeResult::Changed } );
            listChangedPath.emplace_back( desc._source.str() );
        }

        if ( changed > 0 )
        {
            // 리플렉션은 비운다. 셰이더가 머티리얼 구조(SW_MATERIAL_BEGIN/END)를 바꿨을 수 있고, 머티리얼은 이 캐시 세대를 보고 레이아웃을
            // 다시 맞춘다(Material::isShaderLayoutSynced). 비우지 않으면 맞춘 레이아웃이 옛 셰이더 것 그대로 남는다.
            shaderCache.getReflectionManifests().clear();
        }
        if ( listChangedPath.empty() == false )
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            removeRetriedPipelines( _listLastFailure, listChangedPath );
        }
        // 알림은 항목을 바꾸고 리플렉션을 비운 뒤에 한다 — 받는 쪽(렌더러)이 PSO 를 다시 만들 때 새 바이트코드 · 레이아웃을 집는다.
        if ( listChangedPath.empty() == false && _onAnyRecompiled.isBound() )
            _onAnyRecompiled.get()( listChangedPath );

        if ( pTracker != nullptr )
        {
            pTracker->recordBatch( HotReloadType::Shader, listReloadResult );
            pTracker->recordElapsed( HotReloadType::Shader, stopwatch.getElapsed() );
        }
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            // 되돌린 PSO 의 줄은 남긴다 — 이번에 셰이더가 바뀐 것은 알리기 전에 지웠고, 남은 것은 다시 만들어 보지 않아 되돌린 채이거나 이번 알림 뒤에 다시 온 것이다.
            _listLastFailure = mergeBatchFailures( std::move( listFailure ), std::move( _listLastFailure ) );
        }
        _failureSerial.fetch_add( 1, std::memory_order_release );
        _completedPassCount.fetch_add( 1, std::memory_order_release ); // 실패 목록을 바꾼 뒤다 — 수가 바뀐 것을 본 쪽이 이 묶음의 목록을 읽는다
        SW_LOG_INFO_ID( "ShaderRecompiler.ShaderReloadCheckedUpdated", "Shader reload: %# checked, %# updated, %# failed.",
                        static_cast<uint32>( listToCompile.size() ), changed, failed );
    }

    void ShaderRecompiler::shutdown()
    {
        UniqueLock<shared_mutex> lock{ _mutex };
        _listPendingReload.clear();
        _bInitialized.store( false, std::memory_order_release );
    }
} // namespace sw
