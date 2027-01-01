#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

#include "Core/Base/atomic.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Diagnostics/ScopedProgressReport.h"
#include "Core/Hash/Hash.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Content/CookCodeDigest.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingValidator.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderBackendRunResult.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompileClaims.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompileSession.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderDeadCodeStripper.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderMessageText.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceRecord.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

#include "sw/config/ScriptReadMembers/ShaderCompiler.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    // 안쪽 도우미(캐시 쓰기 · 컴파일 단계)도 로그를 남기므로 맨 앞에 둔다.
    namespace
    {
        struct ShaderCompilerInternal
        {
            /** @brief 렌더 정책 값 하나의 셰이더 매크로 이름과 엔진 설정에서 읽는 함수입니다. 설정 파일이 정본이고 셰이더는 기본값을 두지 않는다(없으면 #error). */
            struct PolicyRow
            {
                const utf8* _pMacro;
                float32 ( *_pfnRead )( const RenderSettings& render );
            };

            static const PolicyRow& getPolicyRow( ShaderEnginePolicy::Value value )
            {
                using Value                      = ShaderEnginePolicy::Value;
                static constexpr auto kArrPolicy = EnumArray<Value, PolicyRow>::makeKeyed( {
                    {             Value::TaaHistoryWeight,                   { "SW_TAA_HISTORY_WEIGHT", []( const RenderSettings& render )
                   { return render._taaHistoryWeight; } }},
                    {              Value::ProbeNormalBias,        { "SW_PROBE_NORMAL_BIAS", []( const RenderSettings& render )
        { return render._probeVisibility._normalBias; } }},
                    {                Value::ProbeViewBias,          { "SW_PROBE_VIEW_BIAS", []( const RenderSettings& render )
          { return render._probeVisibility._viewBias; } }},
                    {           Value::ProbeBackfaceFloor,     { "SW_PROBE_BACKFACE_FLOOR", []( const RenderSettings& render )
     { return render._probeVisibility._backfaceFloor; } }},
                    {       Value::ProbeChebyshevExponent, { "SW_PROBE_CHEBYSHEV_EXPONENT", []( const RenderSettings& render )
 { return render._probeVisibility._chebyshevExponent; } }},
                    {          Value::TaaMinHistoryWeight,                { "SW_TAA_MIN_HISTORY_WEIGHT", []( const RenderSettings& render )
                { return render._taaMinHistoryWeight; } }},
                    {         Value::TaaVarianceClipGamma,               { "SW_TAA_VARIANCE_CLIP_GAMMA", []( const RenderSettings& render )
               { return render._taaVarianceClipGamma; } }},
                    {      Value::TaaVelocityRejectPixels,            { "SW_TAA_VELOCITY_REJECT_PIXELS", []( const RenderSettings& render )
            { return render._taaVelocityRejectPixels; } }},
                    {Value::TaaTranslucentVelocityOpacity,      { "SW_TAA_TRANSLUCENT_VELOCITY_OPACITY", []( const RenderSettings& render )
      { return render._taaTranslucentVelocityOpacity; } }},
                    {       Value::AutoExposureLowPercent,             { "SW_AUTO_EXPOSURE_LOW_PERCENT", []( const RenderSettings& render )
             { return render._autoExposureLowPercent; } }},
                    {      Value::AutoExposureHighPercent,            { "SW_AUTO_EXPOSURE_HIGH_PERCENT", []( const RenderSettings& render )
            { return render._autoExposureHighPercent; } }},
                    {  Value::AutoExposureHistogramLogMin,        { "SW_AUTO_EXPOSURE_HISTOGRAM_LOG_MIN", []( const RenderSettings& render )
        { return render._autoExposureHistogramLogMin; } }},
                    {  Value::AutoExposureHistogramLogMax,        { "SW_AUTO_EXPOSURE_HISTOGRAM_LOG_MAX", []( const RenderSettings& render )
        { return render._autoExposureHistogramLogMax; } }},
                } );
                return kArrPolicy[value];
            }

            /**
             * @brief 셰이더 컴파일의 DDC(`DerivedDataCache` 의 `Shader` 버킷)를 엽니다. 기동이 한 번 부른다(층 설정은 프로세스 동안 같다).
             * @details 열지 못한 결과도 그대로 둔다. 컴파일이 그 오류로 실패하고, 셰이더를 컴파일하지 않는 실행은 기동을 멈추지 않는다.
             *          층 설정은 개발 설정 파일(`Config/Dev`)이라 소스 트리 밖(배포본)에서는 열지 않고 오류를 둔다 — 배포본은 쿠킹한 바이트코드만 읽어 컴파일하지 않는다.
             */
            static shared_ptr<const expected<DerivedDataCache>> openDerivedDataCache()
            {
                if ( EngineDefaultSettingsAutoRegister::isSourceTree() == false )
                    return make_shared<expected<DerivedDataCache>>( unexpected( Error{ Error::Type::Unsupported, "a package does not compile shaders", "DerivedDataCache" } ) );
                return make_shared<expected<DerivedDataCache>>( DerivedDataCache::open( DerivedDataBucket::Shader ) );
            }

            /**
             * @brief 경고 목록(`ShaderWarningPolicy`)을 읽습니다. 기동이 한 번 부른다. 목록을 바꾸면 도구 지문이 바뀌어 프로세스를 다시 띄워야 맞는다. 읽기 오류도 DDC 처럼 그대로 둔다.
             * @details 소스 트리 밖(배포본)에서는 DDC 와 같은 까닭으로 개발 설정 파일을 읽지 않는다.
             */
            static shared_ptr<const expected<ShaderWarningPolicy>> readWarningPolicy()
            {
                if ( EngineDefaultSettingsAutoRegister::isSourceTree() == false )
                    return make_shared<expected<ShaderWarningPolicy>>( unexpected( Error{ Error::Type::Unsupported, "a package does not compile shaders", "ShaderWarningPolicy" } ) );
                return make_shared<expected<ShaderWarningPolicy>>( ConfigReader::readConfig( ShaderWarningPolicy::kConfigFile ) );
            }

            /** @brief 기동이 열어 둔 DDC 입니다(컴파일 워커에서 부른다). */
            static const expected<DerivedDataCache>& getDerivedDataCache()
            {
                return engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getSettings<EngineStartupSettings<expected<DerivedDataCache>, &ShaderCompilerInternal::openDerivedDataCache>>();
            }

            /** @brief 기동이 읽어 둔 경고 목록입니다(컴파일 워커에서 부른다). */
            static const expected<ShaderWarningPolicy>& getWarningPolicy()
            {
                return engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getSettings<EngineStartupSettings<expected<ShaderWarningPolicy>, &ShaderCompilerInternal::readWarningPolicy>>();
            }

            /** @brief 컴파일 한 건의 동작 — 작업 키의 쿠커 쪽 값과 기록을 찾는 동작 키입니다. */
            struct CompileAction
            {
                CookJobDesc _jobDesc;            ///< 요청 · 도구가 정하는 값(소스 내용은 작업의 입력이라 들지 않는다)
                uint64      _actionKey{ 0 };     ///< 기록을 찾는 키 — 주 소스의 내용까지 든다(가지를 오가도 판마다 기록이 남는다)
                uint64      _sourceHash{ 0 };    ///< 주 소스의 내용 해시
                uint64      _fxcHash{ 0 };       ///< DXBC 요청이면 실린 FXC 의 내용 해시(`getFxcLibraryHash`), 아니면 0
                bool        _bUseCache{ false }; ///< 거짓이면 DDC 를 쓰지 않는다(실린 FXC 의 판을 모른다)
            };

            /** @brief 전처리한 글의 DDC 키와 그 서술입니다(`makeSourceKey`). */
            struct SourceKey
            {
                uint64 _key{ 0 };
                string _description;
            };

            /** @brief 컴파일 한 건의 앞부분 — 요청을 풀어 DDC 에서 찾을 값까지 만든 것입니다. */
            struct CompileSetup
            {
                shared_ptr<const ShaderSourceResolver> _pResolver;
                ShaderBackendParams                    _call; ///< 엔진 define · 단계 매크로를 더한 요청(`makeFullDesc`)과 풀린 소스. include 규칙은 `_pResolver` 의 것이다
                const DerivedDataCache*                _pCache;
                uint64                                 _sourceHash; ///< 주 소스의 내용 해시 — 못 읽으면 0(컴파일도 같은 파일을 읽다 실패한다)
                CompileAction                          _action;
                bool                                   _bWriteRecord{ true }; ///< 요청마다의 기록을 쓴다 — 소스마다 한 파일에 쓰는 묶음(`ShaderRecordScope::Source`)은 쓰지 않는다
            };

            /** @brief `compileHLSL` 이 실제로 컴파일하는 요청입니다 — 엔진 define 과 단계 매크로를 더한다. */
            static ShaderCompileDesc makeFullDesc( const ShaderCompileDesc& requestDesc )
            {
                // 엔진 define 은 모든 컴파일에 더한다(appendEngineDefines) — 값이 동작 키의 define 에 들어 표를 바꾸면 기록이 모두 낡는다(글이 같은 변형은 글 키로 다시 맞는다).
                ShaderCompileDesc desc = requestDesc;
                ShaderCompiler::appendEngineDefines( desc._listDefine, *desc._enginePolicy );
                // 단계 매크로 — 네 백엔드 컴파일 경로(DXC → DXIL · SPIR-V → GL · WGSL, FXC → DXBC)가 모두 이 함수를 지나므로 여기 한 곳에서 넣는다.
                ShaderMacroDefine stageDefine;
                stageDefine._name  = ShaderStageInfo::find( desc._stage )._pStageMacro;
                stageDefine._value = "1";
                desc._listDefine.push_back( std::move( stageDefine ) );
                ShaderCompiler::appendTargetDefines( desc._listDefine, desc._targetFormat );
                return desc;
            }

            /** @brief 컴파일 동작을 만듭니다. @p desc 는 `makeFullDesc` 를 지난 것이고 @p sourceHash 는 주 소스의 내용 해시입니다. */
            static CompileAction makeCompileAction( const ShaderCompileDesc& desc, uint64 sourceHash )
            {
                uint64 fxcHash   = 0;
                bool   bUseCache = true;
                // define 은 정본(정렬)으로 적는다. 받은 차례로 적으면 같은 조합이 차례만 달라 두 벌이 쌓인다. 헤더는 키에 넣지 않는다. 어느 헤더를 열었는지는
                // 컴파일하고 나서야 알아(키는 컴파일 전에 필요하다) 작업의 입력으로 기록하고, 맞출 때 그 기록의 입력이 지금도 같은지 본다(`CookRecord::isFresh`).
                string text;
                text.append( "source=" ).append( desc._source.str() ).append( "\nentry=" ).append( desc._entryPoint );
                text.append( "\nstage=" ).append( to_string( static_cast<uint32>( desc._stage ) ) ).append( "\nprofile=" ).append( ShaderBackendParams::getTargetProfile( desc._stage, desc._targetFormat ) );
                for ( const string& define : ShaderCooker::makeCanonicalDefines( desc._listDefine ) )
                {
                    text.append( "\ndefine=" ).append( define );
                }
                // 디버그 코드젠 여부도 키다(같은 소스의 다른 바이트다).
                text.append( "\ncodegen=" ).append( desc._bDebugCodegen != SW_FALSE ? "dbg" : "opt" ).append( "\n" );
#if defined( SW_PLATFORM_WINDOWS )
                // FXC 는 OS 의 것이라 도구 지문(vcpkg 기록)에 없다 — DXBC 항목만 실린 d3dcompiler 의 내용을 키에 더한다. 못 읽으면 판을 모르므로 캐시하지 않는다.
                const ShaderTargetFormatTable::Info* const pTargetInfo = ShaderTargetFormatTable::find( desc._targetFormat );
                if ( pTargetInfo != nullptr && pTargetInfo->_tool == ShaderCompilerTool::Fxc )
                {
                    fxcHash   = ShaderBackendParams::getFxcLibraryHash();
                    bUseCache = fxcHash != 0;
                    text.append( "fxc=" ).append( to_string( fxcHash ) ).append( "\n" );
                }
#endif
                // 도구 지문 — DXC 나 옵션을 바꾸면 옛 바이트를 돌려주면 안 된다.
                CookJobDesc jobDesc = CookJobDesc::makeShader( ShaderCompiler::getToolchainDigest(), ShaderCooker::getSubfolderForFormat( desc._targetFormat ),
                                                               Hash::compute( string_view{ text }, TextCase::Exact ) );

                text.append( "target=" ).append( jobDesc._target ).append( "\ntoolchain=" ).append( to_string( jobDesc.getCodeDigest() ) );
                text.append( "\nsourceHash=" ).append( to_string( sourceHash ) );
                const uint64 actionKey = Hash::compute( string_view{ text }, TextCase::Exact );
                return CompileAction{ std::move( jobDesc ), actionKey, sourceHash, fxcHash, bUseCache };
            }

            /** @brief 요청 하나의 소스 해석기입니다. include 루트를 풀지 못하면 nullptr 입니다(오류는 남았다). */
            static shared_ptr<const ShaderSourceResolver> createResolver()
            {
                optional<ShaderSourceResolver> resolver = ShaderSourceResolver::make( engine::EngineScopeUtil::getSubsystem<AssetPaths>() );
                if ( resolver.has_value() == false )
                    return nullptr;
                return sw::make_shared<const ShaderSourceResolver>( std::move( *resolver ) );
            }

            /** @brief 요청 @p requestDesc 를 풉니다. 풀지 못하면 까닭이 오류이고 @p log 가 `FailureLog::Log` 면 로그도 남깁니다. @p pSession 은 묶음의 표다(없으면 디스크를 본다). */
            [[nodiscard]] static expected<CompileSetup> makeCompileSetup( const ShaderCompileDesc& requestDesc, ShaderCompileSession* pSession, FailureLog log )
            {
                const bool bReport = log == FailureLog::Log;
                // 엔진 설정 값은 요청이 실어 온 사본만 쓴다 — 컴파일 워커에서 불려 설정을 직접 읽으면 제자리 덮기와 겹친다.
                if ( requestDesc._enginePolicy.has_value() == false )
                {
                    const Error error{ Error::Type::InvalidArgument, "The shader compile request carries no engine policy (ShaderCompileDesc::_enginePolicy) - the requester captures it",
                                       requestDesc._source.str() };
                    if ( bReport )
                        SW_LOG_ERROR_ID( "ShaderCompiler.EnginePolicyMissing", "%#", error );
                    return unexpected( error );
                }
                // 소스는 에셋 경로 하나로 푼다(`ShaderSourceResolver`) - 절대 경로 · 작업 폴더로 추측하지 않는다.
                const shared_ptr<const ShaderSourceResolver> pResolver = pSession != nullptr ? pSession->getResolver() : createResolver();
                if ( pResolver == nullptr )
                    return unexpected( Error{ Error::Type::NotFound, "Shader include domains cannot be found (see the _listAssetSearchPriority error above)" } );
                ShaderCompileDesc desc = makeFullDesc( requestDesc );
                // 묶음은 표가 든 답을 함께 쥔다(변형마다 복사하지 않는다). 묶음 밖 한 건은 한 번 읽은 답을 담는다.
                const shared_ptr<const expected<ShaderCompileInput>> pInput = pSession != nullptr ? pSession->resolve( desc._source ) : shared_ptr<const expected<ShaderCompileInput>>{ sw::make_shared<expected<ShaderCompileInput>>( pResolver->resolve( desc._source ) ) };
                const expected<ShaderCompileInput>&                  input  = *pInput;
                if ( input.has_value() == false )
                {
                    if ( bReport )
                        SW_LOG_ERROR_ID( "ShaderCompiler.SourceUnresolved", "%#", input.error() );
                    return unexpected( input.error() );
                }
                const expected<DerivedDataCache>& cache = getDerivedDataCache();
                if ( cache.has_value() == false )
                {
                    if ( bReport )
                        SW_LOG_ERROR_ID( "ShaderCompiler.DerivedDataUnavailable", "The shader DDC could not be opened (Config/Dev/DevConfig.json:_derivedData): %#", cache.error() );
                    return unexpected( Error{ Error::Type::ExternalFailure, "The shader DDC could not be opened (Config/Dev/DevConfig.json:_derivedData)", cache.error() } );
                }
                const expected<uint64> sourceHash = ContentHash::computeFile( input->_source );
                if ( sourceHash.has_value() == false )
                {
                    if ( bReport )
                        SW_LOG_ERROR_ID( "ShaderCompiler.SourceUnreadable", "%#", sourceHash.error() );
                    return unexpected( sourceHash.error() );
                }
                CompileAction action  = makeCompileAction( desc, *sourceHash );
                string        profile = ShaderBackendParams::getTargetProfile( desc._stage, desc._targetFormat );
                return CompileSetup{
                    pResolver, ShaderBackendParams{ std::move( desc ), *input, &pResolver->getIncludeResolver(), std::move( profile ) },
                    &*cache, *sourceHash, std::move( action )
                };
            }

            /**
             * @brief 전처리한 글 @p text 를 컴파일한 바이트코드의 DDC 키입니다. 진입점이 닿는 글(`ShaderDeadCodeStripper`)이 같으면 같은 셰이더다 — 어느 변형(define 조합)이 그 글을 냈는지는 들지 않는다.
             * @details 변형마다 컴파일하지 않고 닿는 글마다 컴파일한다 — 언리얼이 셰이더 작업을 걷어 낸(`ShaderMinifier`) 전처리 소스의 해시로 겹쳐 합치는 것(`r.ShaderCompiler.PreprocessedCache`)과 같다.
             *          닿는 글이 같은 두 글의 바이트코드는 명령이 같다. 드물게 쓰지 않는 선언이 DXC 안의 번호 차례(DXIL 의 내장 함수 선언 순서, SPIR-V 의 id)만 바꾼다.
             */
            static SourceKey makeSourceKey( const CompileSetup& setup, const vector<uint8>& text )
            {
                const string reachable = ShaderDeadCodeStripper::make( StringUtil::viewBytes( text ), setup._call._desc._entryPoint );
                SourceKey    sourceKey;
                sourceKey._description.append( "Shader preprocessed text\ntarget=" ).append( setup._action._jobDesc._target ).append( "\nprofile=" ).append( setup._call._profile );
                sourceKey._description.append( "\nentry=" ).append( setup._call._desc._entryPoint ).append( "\ntoolchain=" ).append( to_string( setup._action._jobDesc.getCodeDigest() ) );
                sourceKey._description.append( "\nfxc=" ).append( to_string( setup._action._fxcHash ) ).append( "\nlength=" ).append( to_string( reachable.size() ) );
                sourceKey._description.append( "\ntext=" ).append( to_string( Hash::compute( reachable, TextCase::Exact ) ) );
                sourceKey._key = Hash::compute( sourceKey._description, TextCase::Exact );
                return sourceKey;
            }

            /** @brief 바이트코드의 DDC 항목 서술입니다. 바이트코드는 내용 주소다 — 변형 · 글이 달라도 같은 바이트는 한 벌이다(언리얼 Zen 캐시가 레코드와 내용 주소 본문을 나누는 것과 같다). */
            static string makeBytecodeDescription( uint64 bytecodeHash )
            {
                string description;
                description.append( "Shader bytecode\ncontent=" ).append( to_string( bytecodeHash ) ).append( "\n" );
                return description;
            }

            /** @brief 내용 해시가 @p bytecodeHash 인 바이트코드를 DDC 에서 읽습니다. */
            [[nodiscard]] static bool tryLoadBytecode( const DerivedDataCache& cache, uint64 bytecodeHash, vector<uint8>& outBytecode )
            {
                const string description = makeBytecodeDescription( bytecodeHash );
                const uint64 key         = Hash::compute( description, TextCase::Exact );
                const bool   bFound      = cache.tryGet( key, description, outBytecode ) && outBytecode.empty() == false && ContentHash::computeBytesHash( outBytecode ) == bytecodeHash;
                if ( bFound == false )
                    outBytecode.clear();
                return bFound;
            }

            /** @brief 글 키의 항목(바이트코드의 내용 해시)을 찾아 바이트코드까지 읽습니다. */
            [[nodiscard]] static bool tryLoadBytecodeByText( const DerivedDataCache& cache, const SourceKey& sourceKey, vector<uint8>& outBytecode )
            {
                vector<uint8> bytes;
                if ( cache.tryGet( sourceKey._key, sourceKey._description, bytes ) == false )
                    return false;
                ByteReader   reader{ bytes.data(), bytes.size() };
                const uint64 bytecodeHash = reader.readUint64();
                return reader.hasFailed() == false && reader.isFullyRead() && tryLoadBytecode( cache, bytecodeHash, outBytecode );
            }

            /** @brief 글 키의 항목과 바이트코드를 DDC 에 씁니다. 글이 없는 동작(디버그 코드젠)은 바이트코드만 쓴다. */
            [[nodiscard]] static bool storeBytecode( const DerivedDataCache& cache, const SourceKey& sourceKey, const vector<uint8>& bytecode, uint64 bytecodeHash )
            {
                const string description = makeBytecodeDescription( bytecodeHash );
                if ( cache.store( Hash::compute( description, TextCase::Exact ), description, bytecode ) == false )
                    return false;
                vector<uint8> bytes;
                ByteWriter    writer{ bytes };
                writer.writeUint64( bytecodeHash );
                return sourceKey._key == 0 || cache.store( sourceKey._key, sourceKey._description, bytes );
            }

            /** @brief DDC 에서 동작의 기록을 찾아 새것이면 바이트코드까지 읽습니다. 둘 다 맞을 때만 true 입니다. */
            [[nodiscard]] static bool tryLoadCached( const CompileSetup& setup, ShaderCompileSession* pSession, ShaderCompileResult& outResult )
            {
                // 기록의 입력 중 하나라도 달라졌으면 맞은 것이 아니다 — 그 셰이더만 다시 컴파일한다(다른 헤더를 쓰는 셰이더는 그대로다).
                if ( setup._action._bUseCache == false || setup._pCache->readRecord( setup._action._actionKey, outResult._record ) == false )
                    return false;
                const bool bFresh = pSession != nullptr ? pSession->isRecordFresh( outResult._record, setup._action._jobDesc ) : outResult._record.isFresh( setup._action._jobDesc );
                return bFresh && tryLoadBytecode( *setup._pCache, outResult._record._outputHash, outResult._bytecode );
            }

            /** @brief 결과에 작업의 기록을 달고, 동작을 캐시할 수 있으면 기록을 DDC 에 씁니다(바이트코드 항목을 쓴 뒤다 — 기록이 있으면 항목이 있다). 못 쓰면 경고하고 넘어갑니다(다음에 다시 컴파일한다). */
            static void writeRecord( const CompileSetup& setup, const CookJob& job, uint64 bytecodeHash, ShaderCompileResult& inoutResult )
            {
                inoutResult._record      = CookRecord::make( job, bytecodeHash );
                const bool bRecordWanted = setup._action._bUseCache && setup._bWriteRecord;
                if ( bRecordWanted && setup._pCache->writeRecord( setup._action._actionKey, inoutResult._record ) == false )
                    SW_LOG_WARNING_ID( "ShaderCompiler.CouldNotWriteShader", "Could not write the shader DDC entry or record of key %#", setup._action._actionKey );
            }

            /** @brief 컴파일러에 넘겨야 하는 요청 하나입니다 — DDC 에 동작의 기록도 글의 바이트코드도 없다. */
            struct PendingCompile
            {
                CompileSetup      _setup;
                vector<CookInput> _listInput; ///< 주 소스와 전처리가 연 것(없던 후보 포함)
                SourceKey         _sourceKey; ///< 글 키. 0 이면 글로 겹치지 않는 요청(디버그 코드젠)이다
                vector<uint8>     _text;      ///< 전처리한 글. 비면 원본 소스를 바로 컴파일하는 요청(디버그 코드젠)이다

                /** @brief 준비가 모은 입력을 이 요청의 작업 @p job 에 다시 적습니다. 작업은 스레드 사슬에 걸리는 RAII 라 부르는 쪽 스택에 둔다. */
                void recordInputsTo( CookJob& job ) const
                {
                    for ( const CookInput& input : _listInput )
                    {
                        job.recordInput( input );
                    }
                }

                /** @brief 컴파일하지 않을 요청(같은 글을 다른 요청이 컴파일한다)의 컴파일 재료를 놓습니다. 기록에 쓸 것만 남는다. */
                void releaseCompileInput()
                {
                    _setup._call = ShaderBackendParams{};
                    _text        = {};
                }
            };

            /** @brief `compileBatch` 가 결과를 그대로 두는 변환입니다. */
            static ShaderCompileResult copyResult( uint32 /*requestIndex*/, const ShaderCompileResult& result ) { return result; }

            /** @brief 오류 글로 실패 결과를 채웁니다. */
            static void setError( const Error& error, ShaderCompileResult& outResult )
            {
                outResult._errorMessage = StringUtil::toString( error );
            }

            /** @brief 컴파일러가 바이트코드를 내지 못한 호출 @p runResult 의 오류를 남깁니다. */
            static void reportFailure( const CompileSetup& setup, ShaderBackendRunResult runResult, ShaderCompileResult& inoutResult )
            {
                if ( runResult == ShaderBackendRunResult::Rejected )
                    return; // 컴파일러의 오류 글을 이미 남겼다
                // 컴파일러가 출력을 못 냈으면 실패다 - 예전에는 DX12 타깃을 FXC 로 다시 컴파일했지만 FXC 는 SM6 을 못 해 늘 실패했고, DXC 의 진짜 까닭을 FXC 의 글로 덮었다.
                if ( inoutResult._errorMessage.empty() )
                    inoutResult._errorMessage = "The shader compiler produced no output (see the error above)";
                SW_LOG_ERROR_ID( "ShaderCompiler.Path", "%# (Path: %#)", inoutResult._errorMessage.c_str(), setup._call._desc._source.c_str() );
            }

            /**
             * @brief 성공한 컴파일러 호출이 남긴 글(@p inoutResult 의 `_errorMessage`)을 경고 목록으로 가릅니다. 목록 밖 경고가 있으면 실패로 바꾸고 false 입니다.
             * @details 실패면 바이트코드를 비워 DDC 에 들지 않게 한다. 받아 준 경고는 Trace 로만 남기고, 성공한 결과의 `_errorMessage` 는 비운다(그 칸은 실패의 글이다).
             */
            [[nodiscard]] static bool applyWarningPolicy( const CompileSetup& setup, ShaderCompileResult& inoutResult )
            {
                const expected<ShaderWarningPolicy>& policy = getWarningPolicy();
                if ( policy.has_value() == false )
                {
                    inoutResult._errorMessage = "The shader warning list could not be read (Config/Dev/DevConfig.json:_shaderWarning, the log names the key)";
                    SW_LOG_ERROR_ID( "ShaderCompiler.WarningPolicyInvalid", "%# - %#", inoutResult._errorMessage, policy.error().detail() );
                }
                else
                {
                    const string disallowed = policy->findDisallowedWarnings( inoutResult._errorMessage );
                    if ( disallowed.empty() )
                    {
                        if ( inoutResult._errorMessage.empty() == false )
                            SW_LOG_TRACE_ID( "ShaderCompiler.Warning", "%# %#: %#", setup._call._desc._source.c_str(), setup._call._desc._entryPoint, inoutResult._errorMessage );
                        inoutResult._errorMessage.clear();
                        return true;
                    }
                    inoutResult._errorMessage = disallowed;
                    SW_LOG_ERROR_ID( "ShaderCompiler.Warning", "%# %# (%#): warnings outside Config/Dev/DevConfig.json:_shaderWarning fail the compile:\n%#", setup._call._desc._source.c_str(),
                                     setup._call._desc._entryPoint, setup._call._profile, disallowed );
                }
                inoutResult._bytecode.clear();
                inoutResult._bSuccess = false;
                return false;
            }

            /** @brief 메시지 변형인지입니다. 디버그 코드젠도 이 변형은 전처리한 글로 컴파일한다(셰이더에 적은 글을 번호로 바꾸는 자리가 전처리한 글이다). */
            static bool isMessageVariant( const ShaderCompileDesc& desc ) { return VectorUtil::findBy<&ShaderMacroDefine::_name>( desc._listDefine, string_view( kGPUMessagesDefine ) ) != nullptr; }

            /**
             * @brief 전처리한 글 @p inoutText 의 메시지 글을 번호로 바꾸고 글을 DDC 에 적습니다. 못 하면 오류입니다.
             * @details 적지 못해도 컴파일을 실패로 끝낸다 — 바이트코드의 기록만 남으면 다음 실행이 이 자리를 지나지 않아 그 번호는 끝까지 글을 찾지 못한다.
             */
            [[nodiscard]] static expected<void> resolveMessageTexts( const DerivedDataCache& cache, vector<uint8>& inoutText )
            {
                string                                    resolved;
                const expected<vector<ShaderMessageText>> listText = ShaderMessageText::resolveAll( StringUtil::viewBytes( inoutText ), resolved );
                if ( listText.has_value() == false )
                    return unexpected( listText.error() );
                if ( listText->empty() )
                    return {};
                for ( const ShaderMessageText& message : *listText )
                {
                    const string                      description = ShaderMessageText::makeCacheDescription( message._id );
                    const uint64                      key         = Hash::compute( description, TextCase::Exact );
                    vector<uint8>                     bytes;
                    const bool                        bFound = cache.tryGet( key, description, bytes );
                    const optional<ShaderMessageText> old    = bFound ? ShaderMessageText::decode( message._id, bytes ) : nullopt;
                    const bool                        bSame  = old.has_value() && old->_source == message._source && old->_format == message._format;
                    if ( bSame )
                        continue;
                    if ( old.has_value() )
                        return unexpected( Error{ Error::Type::InvalidArgument, "다른 셰이더 파일의 메시지 글과 번호가 겹친다. 글을 조금 바꾼다", message._format } );
                    if ( cache.store( key, description, message.encode() ) == false )
                        return unexpected( Error{ Error::Type::ExternalFailure, "셰이더 메시지 글을 셰이더 DDC 에 적지 못했다", message._format } );
                }
                const uint8* const pResolved = reinterpret_cast<const uint8*>( resolved.data() );
                inoutText.assign( pResolved, pResolved + resolved.size() );
                return {};
            }

            /** @brief DDC 적중이면 @p outResult 를 채우고, 컴파일해야 하면 그 재료를 돌려줍니다. 빈 값인데 성공이 아니면 실패다(오류 글을 담았다). */
            [[nodiscard]] static optional<PendingCompile> prepare( CompileSetup opened, ShaderCompileSession* pSession, ShaderCompileResult& outResult )
            {
                outResult = ShaderCompileResult{};
                PendingCompile      pending{ std::move( opened ), {}, {}, {} };
                const CompileSetup& setup = pending._setup;
                if ( tryLoadCached( setup, pSession, outResult ) )
                {
                    outResult._bSuccess = true;
                    return nullopt;
                }
                outResult._record = CookRecord{};

                // 이 컴파일의 작업 — 주 소스와 include 규칙이 읽은 것(없던 후보 포함)이 입력으로 적힌다. 컴파일러의 include 처리기는 이 스레드에서 불린다.
                CookJob job{ setup._action._jobDesc };
                if ( job.recordDiskInput( setup._call._input._source, setup._sourceHash ) == false )
                {
                    outResult._errorMessage = "The shader source could not be recorded as a cook input (see the error above).";
                    return nullopt;
                }

                // 같은 이름의 헤더가 엔진 헤더를 가리면 어느 쪽이 쓰였는지 알 수 없다 — 실제로 컴파일하기 전에 오류로 멈춘다. DDC 적중 뒤에 본다: 폴더를 재귀로 훑는 검사라
                // 요청마다 하면 적중도 느려지고, 맞은 항목의 기록은 없던 후보 자리까지 적어 가리는 헤더가 새로 생기면 이미 낡음이다(`CookRecord::isFresh`).
                // 언리얼도 셰이더 맵 DDC 조회가 컴파일 준비(include 검사)보다 먼저다.
                vector<string>  listShadowed;
                const DiskPath& shadersFolder = setup._call._input._shadersFolder;
                const bool      bClean        = pSession != nullptr ? pSession->validateNoShadowedHeaders( shadersFolder, listShadowed ) : setup._call._pIncludeResolver->validateNoShadowedHeaders( shadersFolder, listShadowed );
                if ( bClean == false )
                {
                    for ( const string& problem : listShadowed )
                    {
                        outResult._errorMessage += problem;
                        outResult._errorMessage += '\n';
                    }
                    if ( outResult._errorMessage.empty() )
                        outResult._errorMessage = "Shader headers could not be checked for shadowing (see the error above).";
                    SW_LOG_ERROR_ID( "ShaderCompiler.HeaderShadowed", "%#", outResult._errorMessage );
                    outResult._record = CookRecord::make( job, 0 );
                    return nullopt;
                }

                // 전처리한 글로 한 번 더 찾는다 — 이 글을 낸 다른 변형이 이미 컴파일했으면 그 바이트코드다(`makeSourceKey`). include 처리기가 이 스레드의 작업에 입력을 적으므로
                // 적중이어도 이 변형의 기록이 온전하다. 디버그 코드젠은 원본 소스를 바로 컴파일한다(메시지 변형만 전처리를 거친다).
                const bool bDebugCodegen = setup._call._desc._bDebugCodegen != SW_FALSE;
                if ( bDebugCodegen == false || isMessageVariant( setup._call._desc ) )
                {
                    const ShaderBackendRunResult runResult = setup._call.run( ShaderBackendStep::Preprocess, pending._text, outResult );
                    if ( runResult != ShaderBackendRunResult::Succeeded )
                    {
                        reportFailure( setup, runResult, outResult );
                        outResult._record = CookRecord::make( job, 0 ); // 전처리가 #error 에서 멈춰도 그때까지 연 include 가 입력이다
                        return nullopt;
                    }
                    if ( applyWarningPolicy( setup, outResult ) == false ) // 전처리 경고(매크로 다시 정의 등)는 전처리한 글을 컴파일할 때 다시 나오지 않는다
                    {
                        outResult._record = CookRecord::make( job, 0 );
                        return nullopt;
                    }
                    const expected<void> messages = resolveMessageTexts( *setup._pCache, pending._text );
                    if ( messages.has_value() == false )
                    {
                        setError( messages.error(), outResult );
                        SW_LOG_ERROR_ID( "ShaderCompiler.MessageText", "%# (Path: %#)", outResult._errorMessage, setup._call._desc._source.c_str() );
                        outResult._record = CookRecord::make( job, 0 );
                        return nullopt;
                    }
                }
                // 글 키는 최적화한 바이트코드의 것이다. 디버그 코드젠은 글로 겹치지 않는다(키 0).
                if ( bDebugCodegen == false )
                {
                    pending._sourceKey = makeSourceKey( setup, pending._text );
                    if ( setup._action._bUseCache && tryLoadBytecodeByText( *setup._pCache, pending._sourceKey, outResult._bytecode ) )
                    {
                        outResult._bSuccess = true;
                        writeRecord( setup, job, ContentHash::computeBytesHash( outResult._bytecode ), outResult );
                        return nullopt;
                    }
                }
                pending._listInput = job.getInputs();
                return pending;
            }

            /** @brief 다른 요청이 컴파일한 바이트코드를 쓰는 요청의 기록을 씁니다. */
            static void writeSharedRecord( const PendingCompile& pending, uint64 bytecodeHash, ShaderCompileResult& inoutResult )
            {
                CookJob job{ pending._setup._action._jobDesc };
                pending.recordInputsTo( job );
                writeRecord( pending._setup, job, bytecodeHash, inoutResult );
            }

            /** @brief 같은 글을 다른 요청이 컴파일하다 진 요청의 입력 기록입니다(바이트코드 해시 0). 받은 결과의 기록은 컴파일한 요청의 것이라 define 이 달라 키가 다르다. */
            static CookRecord makeFailedRecord( const PendingCompile& pending )
            {
                CookJob job{ pending._setup._action._jobDesc };
                pending.recordInputsTo( job );
                return CookRecord::make( job, 0 );
            }

            /** @brief 요청을 컴파일해 바이트코드와 기록을 DDC 에 씁니다. */
            static void compilePending( PendingCompile& pending, ShaderCompileResult& outResult )
            {
                outResult                      = ShaderCompileResult{};
                const CompileSetup&      setup = pending._setup;
                const ShaderCompileDesc& desc  = setup._call._desc;
                CookJob                  job{ setup._action._jobDesc }; // 디버그 코드젠은 여기서 include 를 연다
                pending.recordInputsTo( job );
                // 캐시에 없어 실제로 컴파일하는 것만 알린다 — 빈 캐시의 첫 실행은 수 분 동안 이 줄만 나온다. 이 줄이 "멈춘 것이 아니라 일하는 중" 의 증거다
                // (백엔드마다 실행의 정지 감시가 자식 로그가 자라는지로 본다 — AutomationPerBackend). 캐시가 찬 실행은 한 줄도 내지 않는다(언리얼 셰이더 컴파일 진행 줄과 같은 자리).
                const MonotonicNanoseconds compileStart = MonotonicClock::now();
                // 위 줄은 컴파일이 끝나야 찍힌다 — 한 번이 정지 시한보다 긴 컴파일(fxc 의 큰 셰이더)도 일하는 중임을 간격마다 알린다.
                StringBuilder<constant::buffer::kMax256> progressBuilder;
                progressBuilder.appendFormat( "%# %# (%#) compile", desc._source.c_str(), desc._entryPoint, setup._call._profile );
                const ScopedProgressReport   progress{ progressBuilder.toString() };
                const ShaderBackendStep      step      = pending._text.empty() ? ShaderBackendStep::CompileSource : ShaderBackendStep::CompilePreprocessed; // 전처리하지 않은 요청(디버그 코드젠)은 원본을 컴파일한다
                const ShaderBackendRunResult runResult = setup._call.run( step, pending._text, outResult );
                if ( runResult != ShaderBackendRunResult::Succeeded )
                {
                    reportFailure( setup, runResult, outResult );
                    outResult._record = CookRecord::make( job, 0 );
                    return;
                }
                if ( applyWarningPolicy( setup, outResult ) == false )
                {
                    outResult._record = CookRecord::make( job, 0 );
                    return;
                }
                const uint64 bytecodeHash = ContentHash::computeBytesHash( outResult._bytecode );
                const bool   bStored      = setup._action._bUseCache && outResult._bytecode.empty() == false && storeBytecode( *setup._pCache, pending._sourceKey, outResult._bytecode, bytecodeHash );
                if ( setup._action._bUseCache && bStored == false )
                    SW_LOG_WARNING_ID( "ShaderCompiler.CouldNotWriteShader", "Could not write the shader DDC entry or record of key %#", setup._action._actionKey );
                if ( bStored )
                    writeRecord( setup, job, bytecodeHash, outResult );
                else
                    outResult._record = CookRecord::make( job, bytecodeHash );
                SW_LOG_INFO_ID( "ShaderCompiler.CompiledOnCacheMiss", "Compiled %# %# (%#) in %# ms", desc._source.c_str(), desc._entryPoint.c_str(), setup._call._profile.c_str(),
                                ( MonotonicClock::now() - compileStart ).toMilliseconds() );
            }

            /** @brief 같은 소스 · 형식의 요청이 이어지게 세운 요청 번호입니다. 같은 무리 안은 목록의 차례다. */
            static vector<uint32> makeGroupedOrder( const vector<ShaderCompileDesc>& listDesc )
            {
                vector<uint32> listOrder( listDesc.size() );
                for ( uint32 index = 0; index < static_cast<uint32>( listOrder.size() ); ++index )
                {
                    listOrder[index] = index;
                }
                VectorUtil::sort<SortStability::Stable>( listOrder, [&listDesc]( uint32 left, uint32 right )
                {
                    if ( listDesc[left]._targetFormat != listDesc[right]._targetFormat )
                        return listDesc[left]._targetFormat < listDesc[right]._targetFormat;
                    return listDesc[left]._source.str() < listDesc[right]._source.str();
                } );
                return listOrder;
            }

            /** @brief 세운 순서 @p listOrder 의 @p begin 에서 시작하는 무리(같은 소스 · 형식)의 끝입니다. */
            static size_t findGroupEnd( const vector<ShaderCompileDesc>& listDesc, const vector<uint32>& listOrder, size_t begin )
            {
                const ShaderCompileDesc& first     = listDesc[listOrder[begin]];
                size_t                   end       = begin + 1;
                const auto               isInGroup = [&]( size_t index )
                {
                    const ShaderCompileDesc& desc = listDesc[listOrder[index]];
                    return desc._targetFormat == first._targetFormat && desc._source.str() == first._source.str();
                };
                while ( end < listOrder.size() && isInGroup( end ) )
                {
                    ++end;
                }
                return end;
            }

            /** @brief 소스 하나의 기록(`ShaderSourceRecord`)과 입력 목록마다 지금도 맞는지입니다. */
            struct LoadedRecord
            {
                string             _description; ///< DDC 항목 서술
                ShaderSourceRecord _record;
                vector<uint8>      _listFresh; ///< 입력 목록마다 1 이면 지금도 맞다

                uint64 getKey() const { return Hash::compute( _description, TextCase::Exact ); }
                /** @brief 동작의 결과입니다. 없거나 입력이 낡았으면 nullptr 입니다. */
                const ShaderSourceRecord::Entry* findFresh( uint64 actionKey ) const
                {
                    const ShaderSourceRecord::Entry* const pEntry = _record.find( actionKey );
                    return pEntry != nullptr && _listFresh[pEntry->_inputListIndex] != 0 ? pEntry : nullptr;
                }
            };

            /** @brief 요청의 소스 기록을 DDC 에서 찾습니다(같은 소스 · 형식의 요청은 모두 같은 기록이다). 없으면 빈 기록입니다(서술은 채운다). */
            static LoadedRecord findSourceRecord( const DerivedDataCache& cache, const ShaderCompileDesc& desc, const CompileAction& action, ShaderCompileSession& session )
            {
                LoadedRecord source;
                source._description = ShaderSourceRecord::makeKeyDescription( desc._source.str(), action._jobDesc._target, action._jobDesc.getCodeDigest(), action._sourceHash );
                vector<uint8> bytes;
                if ( cache.tryGet( source.getKey(), source._description, bytes ) == false || source._record.read( bytes ) == false )
                    source._record = ShaderSourceRecord{};
                for ( const vector<CookInput>& listInput : source._record.getInputLists() )
                {
                    source._listFresh.push_back( session.isEveryInputFresh( listInput ) ? 1 : 0 );
                }
                return source;
            }

            /** @brief 소스 기록 @p source 에 요청 @p setup 의 지금 맞는 결과가 있으면 바이트코드와 기록을 @p outResult 에 채웁니다. */
            [[nodiscard]] static bool tryLoadFromSourceRecord( const CompileSetup& setup, const LoadedRecord& source, ShaderCompileResult& outResult )
            {
                const ShaderSourceRecord::Entry* const pEntry = source.findFresh( setup._action._actionKey );
                if ( pEntry == nullptr || tryLoadBytecode( *setup._pCache, pEntry->_bytecodeHash, outResult._bytecode ) == false )
                    return false;
                outResult._record._listInput  = source._record.getInputLists()[pEntry->_inputListIndex];
                outResult._record._outputHash = pEntry->_bytecodeHash;
                outResult._record._key        = CookJob::computeKey( setup._action._jobDesc, outResult._record._listInput );
                outResult._bSuccess           = true;
                return true;
            }

            /** @brief 동작의 지금 맞는 바이트코드 해시입니다 — 소스 기록, 없으면 요청마다의 기록(실행 중 컴파일 · 데우기가 쓴 것). */
            static optional<uint64> findCurrentHash( const DerivedDataCache& cache, const LoadedRecord& source, const CompileAction& action, ShaderCompileSession& session )
            {
                const ShaderSourceRecord::Entry* const pEntry = source.findFresh( action._actionKey );
                if ( pEntry != nullptr )
                    return pEntry->_bytecodeHash;
                CookRecord record;
                if ( cache.readRecord( action._actionKey, record ) && session.isRecordFresh( record, action._jobDesc ) )
                    return record._outputHash;
                return nullopt;
            }

            /** @brief 요청마다 동작을 만드는 일의 입력입니다(`findCurrentBytecodeHashes`) — 워커는 제 칸에만 쓴다. */
            struct ActionJob
            {
                const vector<ShaderCompileDesc>* _pListDesc{ nullptr };
                ShaderCompileSession*            _pSession{ nullptr };

                void operator()( uint32 index, optional<CompileAction>& outAction ) const
                {
                    const ShaderCompileDesc& desc = ( *_pListDesc )[index];
                    if ( desc._enginePolicy.has_value() == false )
                        return;
                    const shared_ptr<const expected<ShaderCompileInput>> pInput = _pSession->resolve( desc._source );
                    if ( pInput->has_value() == false )
                        return;
                    const expected<uint64> hash = ContentHash::computeFile( ( *pInput )->_source );
                    if ( hash.has_value() ) // 소스를 읽지 못하면 동작이 없다 — 그 요청은 지금 바이트코드가 없는 것으로 센다
                        outAction = makeCompileAction( makeFullDesc( desc ), *hash );
                }
            };

            /**
             * @brief 묶음 컴파일 한 토막(소스 무리 여럿, `kChunkSize` 요청 남짓)의 상태입니다. 단계마다 병렬로 돌고 단계 사이에서 모인다.
             * @details 토막으로 나누는 것은 컴파일을 기다리는 글(변형마다 ~160 KB)의 상한을 두려는 것이다. 무리는 나누지 않는다 — 소스의 기록 하나가 무리 하나다.
             */
            class BatchChunk
            {
            public:
                static constexpr size_t kChunkSize = 16384; ///< 글을 쥐는 것은 컴파일할 요청뿐이라(개발 굽기 5 만 7 천 요청에 3,548) 토막 하나가 200 MB 를 넘지 않는다. 작으면 토막 끝마다 워커가 논다

                /** @param listOrder 세운 요청 번호 가운데 이 토막의 [@p begin, @p end) */
                BatchChunk( const vector<ShaderCompileDesc>& listDesc, const vector<uint32>& listOrder, size_t begin, size_t end, ShaderRecordScope recordScope, ShaderCompileSession& session,
                            const Delegate<void( uint32, const ShaderCompileResult& )>& writeSlot )
                    : _listDesc{ listDesc }
                    , _listRequest( listOrder.begin() + static_cast<ptrdiff_t>( begin ), listOrder.begin() + static_cast<ptrdiff_t>( end ) )
                    , _session{ session }
                    , _writeSlot{ writeSlot }
                    , _listSetup{}
                    , _listActionKey{}
                    , _listPending{}
                    , _listWritten{}
                    , _listGroup{}
                    , _listGroupIndex{}
                    , _listWinner{}
                    , _listFollower{}
                    , _listCompileOrder{}
                    , _recordScope{ recordScope }
                    , _listResult{}
                    , _mapWinner{}
                    , _mutex{}
                {
                    const size_t requestCount = end - begin;
                    _listSetup.resize( requestCount );
                    _listActionKey.resize( requestCount, 0 );
                    _listPending.resize( requestCount );
                    _listWritten.resize( requestCount );
                    _listGroupIndex.resize( requestCount, 0 );
                }

                void run()
                {
                    bindSlots();
                    runStage( _listRequest.size(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &BatchChunk::resolveRange, this ) );
                    if ( _recordScope == ShaderRecordScope::Source )
                        collectSourceRecords();
                    bindSlots();
                    runStage( _listRequest.size(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &BatchChunk::prepareRange, this ) );
                    splitPending();
                    bindSlots();
                    runStage( _listWinner.size(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &BatchChunk::compileRange, this ) );
                    runStage( _listFollower.size(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &BatchChunk::finishRange, this ) );
                    if ( _recordScope == ShaderRecordScope::Source )
                        writeSourceRecords();
                }

            private:
                /** @brief 병렬 단계의 칸 창을 지금 칸으로 다시 잡습니다(한 스레드 — 단계 사이). */
                void bindSlots()
                {
                    _listSlotSetup          = span<optional<CompileSetup>>( _listSetup.data(), _listSetup.size() );
                    _listSlotActionKey      = span<uint64>( _listActionKey.data(), _listActionKey.size() );
                    _listSlotPendingCompile = span<optional<PendingCompile>>( _listPending.data(), _listPending.size() );
                    _listSlotWrittenResult  = span<WrittenResult>( _listWritten.data(), _listWritten.size() );
                    _listSlotResult         = span<ShaderCompileResult>( _listResult.data(), _listResult.size() );
                    _listSlotRequest        = span<const uint32>( _listRequest.data(), _listRequest.size() );
                    _listSlotGroupIndex     = span<const uint32>( _listGroupIndex.data(), _listGroupIndex.size() );
                    _listSlotGroup          = span<const Group>( _listGroup.data(), _listGroup.size() );
                    _listSlotWinner         = span<const uint32>( _listWinner.data(), _listWinner.size() );
                    _listSlotFollower       = span<const Follower>( _listFollower.data(), _listFollower.size() );
                    _listSlotCompileOrder   = span<const uint32>( _listCompileOrder.data(), _listCompileOrder.size() );
                }

                /** @brief 같은 글을 다른 요청이 컴파일하는 요청 하나입니다. */
                struct Follower
                {
                    uint32 _index;       ///< 토막 안 번호
                    uint32 _resultIndex; ///< 글을 컴파일한 요청의 `_listResult` 자리
                };
                /** @brief 소스 기록에 적을 요청 하나의 결과입니다. 해시가 0 이면 없다(실패 · 캐시하지 않는 요청). */
                struct WrittenResult
                {
                    vector<CookInput> _listInput;
                    uint64            _actionKey{ 0 };
                    uint64            _bytecodeHash{ 0 };
                    bool              _bFromRecord{ false }; ///< 소스 기록에서 왔다
                };
                /** @brief 소스 무리 하나입니다(토막 안 [_begin, _end)). */
                struct Group
                {
                    size_t       _begin{ 0 };
                    size_t       _end{ 0 };
                    LoadedRecord _source;
                };

                static void runStage( size_t count, const ParallelBlockDelegate& body ) { EngineThreadAccess::parallelFor( static_cast<uint32>( count ), ParallelSchedule::serialBelow( 1 ), body ); }

                /** @brief 요청을 풉니다. 풀지 못한 요청은 여기서 끝난다. */
                void resolveRange( uint32 start, uint32 end )
                {
                    for ( uint32 index = start; index < end; ++index )
                    {
                        expected<CompileSetup> opened = makeCompileSetup( _listDesc[_listSlotRequest[index]], &_session, FailureLog::Log );
                        if ( opened.has_value() )
                        {
                            opened->_bWriteRecord     = _recordScope == ShaderRecordScope::Request;
                            _listSlotActionKey[index] = opened->_action._actionKey;
                            _listSlotSetup[index]     = std::move( *opened );
                            continue;
                        }
                        ShaderCompileResult result;
                        setError( opened.error(), result );
                        _writeSlot( _listSlotRequest[index], result );
                    }
                }

                void collectSourceRecords()
                {
                    for ( size_t begin = 0; begin < _listRequest.size(); begin = findGroupEnd( _listDesc, _listRequest, begin ) )
                    {
                        Group group;
                        group._begin = begin;
                        group._end   = findGroupEnd( _listDesc, _listRequest, begin );
                        for ( size_t index = group._begin; index < group._end; ++index )
                        {
                            _listGroupIndex[index]                   = static_cast<uint32>( _listGroup.size() );
                            const optional<CompileSetup>& setup      = _listSlotSetup[index];
                            const bool                    bUsesCache = setup.has_value() && setup->_action._bUseCache;
                            if ( group._source._description.empty() && bUsesCache )
                                group._source = findSourceRecord( *setup->_pCache, setup->_call._desc, setup->_action, _session );
                        }
                        _listGroup.push_back( std::move( group ) );
                    }
                }

                /** @brief 요청 @p index 의 결과를 소스 기록에서 찾습니다. */
                [[nodiscard]] bool tryGetInSourceRecord( uint32 index, ShaderCompileResult& outResult )
                {
                    if ( _recordScope != ShaderRecordScope::Source || _listSlotSetup[index]->_action._bUseCache == false )
                        return false;
                    if ( tryLoadFromSourceRecord( *_listSlotSetup[index], _listSlotGroup[_listSlotGroupIndex[index]]._source, outResult ) == false )
                        return false;
                    _listSlotWrittenResult[index] = WrittenResult{ outResult._record._listInput, _listSlotSetup[index]->_action._actionKey, outResult._record._outputHash, true };
                    return true;
                }

                /** @brief 결과를 소스 기록에 적을 칸에 두고 부른 쪽에 넘깁니다. */
                void deliver( uint32 index, const ShaderCompileResult& result )
                {
                    const bool bRecorded = _recordScope == ShaderRecordScope::Source && result._bSuccess && result._record._listInput.empty() == false;
                    if ( bRecorded )
                        _listSlotWrittenResult[index] = WrittenResult{ result._record._listInput, _listSlotActionKey[index], result._record._outputHash, false };
                    _writeSlot( _listSlotRequest[index], result );
                }

                /** @brief 요청마다 DDC 를 보고, 없으면 전처리해 글 키를 구합니다. 글로 겹치지 않는 요청은 여기서 컴파일합니다. */
                void prepareRange( uint32 start, uint32 end )
                {
                    for ( uint32 index = start; index < end; ++index )
                    {
                        if ( _listSlotSetup[index].has_value() == false )
                            continue;
                        ShaderCompileResult result;
                        if ( tryGetInSourceRecord( index, result ) )
                        {
                            _writeSlot( _listSlotRequest[index], result );
                            continue;
                        }
                        optional<PendingCompile> pending = prepare( std::move( *_listSlotSetup[index] ), &_session, result );
                        _listSlotSetup[index].reset();
                        const bool bShared = pending.has_value() && pending->_sourceKey._key != 0 && pending->_setup._action._bUseCache;
                        if ( pending.has_value() && bShared == false )
                            compilePending( *pending, result );
                        if ( bShared == false )
                        {
                            deliver( index, result );
                            continue;
                        }
                        _listSlotPendingCompile[index] = std::move( pending );
                        claimText( index );
                    }
                }

                /** @brief 같은 글 가운데 번호가 가장 작은 요청이 컴파일합니다 — 나머지는 글을 놓습니다. */
                void claimText( uint32 index )
                {
                    scoped_lock<mutex> lock{ _mutex };
                    const auto [iter, bFirst] = _mapWinner.emplace( _listSlotPendingCompile[index]->_sourceKey._key, index );
                    if ( bFirst )
                        return;
                    const uint32 loser = MathUtil::max( iter->second, index );
                    iter->second       = MathUtil::min( iter->second, index );
                    _listSlotPendingCompile[loser]->releaseCompileInput(); // 앞서 넣은 쪽도 자기 준비를 마친 뒤다
                }

                /** @brief 글마다 컴파일할 요청과 그 결과를 함께 받을 요청을 가릅니다. */
                void splitPending()
                {
                    unordered_map<uint64, uint32> mapResultIndex; // 글 키 → `_listResult` 자리. 컴파일할 요청이 같은 글의 나머지보다 앞선 번호다
                    for ( uint32 index = 0; index < static_cast<uint32>( _listPending.size() ); ++index )
                    {
                        if ( _listSlotPendingCompile[index].has_value() == false )
                            continue;
                        const auto [iter, bWinner] = mapResultIndex.emplace( _listSlotPendingCompile[index]->_sourceKey._key, static_cast<uint32>( _listWinner.size() ) );
                        if ( bWinner )
                            _listWinner.push_back( index );
                        else
                            _listFollower.push_back( Follower{ index, iter->second } );
                    }
                    _listResult.resize( _listWinner.size() );
                    _listCompileOrder.resize( _listWinner.size() );
                    for ( uint32 winner = 0; winner < static_cast<uint32>( _listWinner.size() ); ++winner )
                    {
                        _listCompileOrder[winner] = winner;
                    }
                    VectorUtil::sort<SortStability::Stable>( _listCompileOrder, [this]( uint32 left, uint32 right )
                    { return _listPending[_listWinner[left]]->_text.size() > _listPending[_listWinner[right]]->_text.size(); } );
                }

                /**
                 * @brief 컴파일할 글을 하나씩 가져다 다 떨어질 때까지 컴파일합니다. 받은 구간은 쓰지 않는다.
                 * @details FXC 픽셀 셰이더 하나가 40 초까지 걸리고 무거운 것끼리 이웃한다. 이웃한 여럿을 한 워커에 묶어 주면 나머지가 1 분씩 놀았다. 긴 글부터 하나씩 가져간다.
                 */
                void compileRange( uint32 /*start*/, uint32 /*end*/ )
                {
                    for ( uint32 next = _nextCompile.fetch_add( 1, std::memory_order_relaxed ); next < static_cast<uint32>( _listSlotCompileOrder.size() );
                          next        = _nextCompile.fetch_add( 1, std::memory_order_relaxed ) )
                    {
                        const uint32    winner  = _listSlotCompileOrder[next];
                        PendingCompile& pending = *_listSlotPendingCompile[_listSlotWinner[winner]];
                        compilePending( pending, _listSlotResult[winner] );
                        pending.releaseCompileInput();
                        deliver( _listSlotWinner[winner], _listSlotResult[winner] );
                    }
                }

                /** @brief 글을 컴파일한 요청의 결과에 자기 기록을 달아 넘깁니다. */
                void finishRange( uint32 start, uint32 end )
                {
                    for ( uint32 follower = start; follower < end; ++follower )
                    {
                        const PendingCompile& pending = *_listSlotPendingCompile[_listSlotFollower[follower]._index];
                        ShaderCompileResult   result  = _listSlotResult[_listSlotFollower[follower]._resultIndex];
                        if ( result._bSuccess )
                            writeSharedRecord( pending, result._record._outputHash, result );
                        else
                            result._record = makeFailedRecord( pending );
                        deliver( _listSlotFollower[follower]._index, result );
                    }
                }

                /** @brief 소스 기록에서 오지 않은 결과가 하나라도 있는 무리의 기록을 씁니다. 실패한 요청은 빠진다(다음에 다시 전처리한다). */
                void writeSourceRecords()
                {
                    const expected<DerivedDataCache>& cache = getDerivedDataCache();
                    for ( const Group& group : _listGroup )
                    {
                        ShaderSourceRecord record;
                        bool               bChanged = false;
                        record.addFresh( group._source._record, group._source._listFresh );
                        for ( size_t index = group._begin; index < group._end; ++index )
                        {
                            const WrittenResult& written = _listSlotWrittenResult[index];
                            if ( written._bytecodeHash == 0 )
                                continue;
                            record.add( written._actionKey, written._bytecodeHash, written._listInput );
                            bChanged = bChanged || written._bFromRecord == false;
                        }
                        vector<uint8> bytes;
                        record.write( bytes );
                        const bool bStoreWanted = bChanged && group._source._description.empty() == false && cache.has_value();
                        if ( bStoreWanted && cache->store( group._source.getKey(), group._source._description, bytes ) == false )
                            SW_LOG_WARNING_ID( "ShaderCompiler.CouldNotWriteShader", "Could not write the shader DDC entry or record of key %#", group._source.getKey() );
                    }
                }

            private:
                const vector<ShaderCompileDesc>&                            _listDesc;
                vector<uint32>                                              _listRequest; ///< 토막 안 번호 → 요청 번호
                ShaderCompileSession&                                       _session;
                const Delegate<void( uint32, const ShaderCompileResult& )>& _writeSlot;        ///< 요청마다 꼭 한 번 — 결과 칸은 `ShaderCompiler::compileBatch` 가 쥔다
                vector<optional<CompileSetup>>                              _listSetup;        ///< 요청마다 한 칸. 준비에 들어가면 비운다
                vector<uint64>                                              _listActionKey;    ///< 요청마다 동작 키
                vector<optional<PendingCompile>>                            _listPending;      ///< 요청마다 한 칸. 적중 · 실패 · 바로 컴파일한 요청은 비어 있다
                vector<WrittenResult>                                       _listWritten;      ///< 요청마다 한 칸(소스 기록을 쓰는 묶음만)
                vector<Group>                                               _listGroup;        ///< 소스 무리(소스 기록을 쓰는 묶음만)
                vector<uint32>                                              _listGroupIndex;   ///< 요청마다 `_listGroup` 자리
                vector<uint32>                                              _listWinner;       ///< 컴파일하는 요청(토막 안 번호)
                vector<Follower>                                            _listFollower;     ///< 같은 글의 나머지 요청
                vector<uint32>                                              _listCompileOrder; ///< `_listWinner` 자리를 긴 글부터 세운 차례
                atomic<uint32>                                              _nextCompile{ 0 }; ///< 다음에 컴파일할 `_listCompileOrder` 자리
                ShaderRecordScope                                           _recordScope;
                vector<ShaderCompileResult>                                 _listResult; ///< `_listWinner` 와 짝
                unordered_map<uint64, uint32>                               _mapWinner;  ///< 글 키 → 컴파일하는 요청
                mutex                                                       _mutex;      ///< `_mapWinner` 와 진 요청의 글
                // 병렬 단계가 칸을 읽고 쓰는 창 — 워커마다 제 칸만 쓴다. `vector::operator[]` 를 워커에서 부르면 겹친 쓰기로 잡힌다(`RaceDetectContext`). 단계 앞에서(한 스레드) 다시 잡는다.
                span<optional<CompileSetup>>   _listSlotSetup{};
                span<uint64>                   _listSlotActionKey{};
                span<optional<PendingCompile>> _listSlotPendingCompile{};
                span<WrittenResult>            _listSlotWrittenResult{};
                span<ShaderCompileResult>      _listSlotResult{};
                span<const uint32>             _listSlotRequest{};
                span<const uint32>             _listSlotGroupIndex{};
                span<const Group>              _listSlotGroup{};
                span<const uint32>             _listSlotWinner{};
                span<const uint32>             _listSlotCompileOrder{};
                span<const Follower>           _listSlotFollower{};
            };

#if defined( SW_HAS_DXC_API )
            /** @brief DXC 라이브러리의 `DxcCreateInstance` 주소를 찾습니다(`ShaderCompiler::findDXCCreateInstance` 가 한 번 부른다). 빌드가 DXC 를 `Bin/ThirdParty` 에 둔다(`sw_copy_dxc_dlls`) - 다른 곳을 찾아다니지 않는다. */
            static void* loadDXCCreateInstance()
            {
                const AbsolutePath libraryPath = DynamicLibrary::findThirdPartyLibraryPath( "dxcompiler" );
                DynamicLibrary     library     = DynamicLibrary::loadAt( libraryPath );
                if ( library.isValid() == false )
                    return nullptr;
                // `DxcCreateInstance2( IMalloc )` 로 엔진 할당기를 넘기지 않는다 — DXC 가 컴파일 중에 처음 만드는 전역(ManagedStatic)이 프로세스 끝까지 남아 종료 누수로 세인다.
                void* const pCreateInstance = library.findSymbol( "DxcCreateInstance" );
                if ( pCreateInstance == nullptr )
                {
                    SW_LOG_WARNING_ID( "ShaderCompiler.LoadedButDxcCreateInstanceNot", "%# loaded but DxcCreateInstance not found", libraryPath.c_str() );
                    return nullptr;
                }
                (void)library.leakForProcessLifetime(); // 함수 정적(`findDXCCreateInstance`)이 주소를 프로세스 끝까지 쥔다
                return pCreateInstance;
            }
#endif

            /** @brief 지문 계산의 본체입니다. 입력만으로 정해집니다(테스트가 상수만으로 같은 값이 나오는지 확인합니다). */
            static uint64 makeToolchainDigest( uint64 compilerCodeDigest, uint32 vulkanTargetVersion, string_view compilerVersion )
            {
                // 칸마다 길이를 앞에 둔다. 십진 글을 이어 붙이기만 하면 "12" + "34" 와 "1" + "234" 가 같은 값이 된다.
                Hasher hasher;
                hasher.add( compilerCodeDigest );
                hasher.add( vulkanTargetVersion );
                hasher.add( compilerVersion, TextCase::Exact );
                return hasher.finish();
            }
        };
    } // namespace

    const ShaderStageInfo& ShaderStageInfo::find( ShaderStage stage ) noexcept
    {
        return EnumNameCache::getEnumData<ShaderStageInfo>( stage < ShaderStage::Count ? stage : ShaderStage::Vertex );
    }

    ShaderEnginePolicy ShaderEnginePolicy::capture()
    {
        const RenderSettings& render = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render;
        ShaderEnginePolicy    policy;
        for ( const ShaderEnginePolicy::Value value : EnumRange<ShaderEnginePolicy::Value>{} )
        {
            policy._arrValue[value] = ShaderCompilerInternal::getPolicyRow( value )._pfnRead( render );
        }
        return policy;
    }

    void ShaderCompiler::appendEngineDefines( vector<ShaderMacroDefine>& inoutList, const ShaderEnginePolicy& enginePolicy )
    {
        // 머티리얼 원소의 채움 칸 앞말 — binding.hlsli 의 SW_MATERIAL_PADDING 이 여기에 번호를 붙이고, 머티리얼은 같은 값으로 채움 칸을 가린다(shaderslot::isMaterialPaddingField).
        ShaderMacroDefine paddingDefine;
        paddingDefine._name  = shaderslot::kMaterialPaddingMacro;
        paddingDefine._value = string( shaderslot::kMaterialPaddingFieldPrefix );
        inoutList.push_back( std::move( paddingDefine ) );
        // 빛 종류마다의 처리(LightTypeTable) — 셰이더가 종류로 거르는 곳(light_data.h LightTypeMask)이 C++ 와 같은 표를 읽는다. 표가 바뀌면 매크로 값이 바뀌어 다시 컴파일한다.
        for ( const LightFeatureFlags ability : EnumRange<LightFeatureFlags>{} )
        {
            ShaderMacroDefine                       maskDefine;
            StringBuilder<constant::buffer::kMax32> maskValueBuilder;
            maskValueBuilder.appendFormat( "%#u", LightTypeTable::computeTypeMask( ability ) );
            maskDefine._name  = EnumNameCache::getEnumText( ability ); // 매크로 이름은 열거자 옆 글이다(`LightFeatureFlags`)
            maskDefine._value = maskValueBuilder.toString();
            inoutList.push_back( std::move( maskDefine ) );
        }
        // 렌더 정책(셰이더가 읽는 몫) — 설정 파일이 정본이고 셰이더는 기본값을 두지 않는다(없으면 #error). 값이 바뀌면 글에 그 값이 든 셰이더만 다시 컴파일한다.
        for ( const ShaderEnginePolicy::Value value : EnumRange<ShaderEnginePolicy::Value>{} )
        {
            ShaderMacroDefine define;
            define._name  = ShaderCompilerInternal::getPolicyRow( value )._pMacro;
            define._value = to_string( enginePolicy._arrValue[value] );
            inoutList.push_back( std::move( define ) );
        }
    }

    void ShaderCompiler::appendTargetDefines( vector<ShaderMacroDefine>& inoutList, RHIBackend targetFormat )
    {
        // 단계 바인딩 한도는 쿠킹 검사 · 장치 검사와 같은 CookContract 값이다. 셰이더는 API 이름 대신 이 값으로 칸을 뺀다(common.hlsli, 언리얼 Platform.ush 의 능력 매크로 자리).
        const auto appendLimitDefine = [&inoutList]( const utf8* pName, optional<uint32> limit )
        {
            if ( limit.has_value() == false )
                return;
            ShaderMacroDefine limitDefine;
            limitDefine._name  = pName;
            limitDefine._value = to_string( *limit );
            inoutList.push_back( std::move( limitDefine ) );
        };
        appendLimitDefine( "SW_STAGE_TEXTURE_UNIT_LIMIT", ShaderBindingValidator::findStageTextureUnitLimit( targetFormat ) );
        appendLimitDefine( "SW_STAGE_STORAGE_BUFFER_LIMIT", ShaderBindingValidator::findStageStorageBufferLimit( targetFormat ) );
    }

    optional<ShaderMessageText> ShaderCompiler::findMessageText( uint32 id )
    {
        const expected<DerivedDataCache>& cache = ShaderCompilerInternal::getDerivedDataCache();
        if ( cache.has_value() == false )
            return nullopt;
        const string  description = ShaderMessageText::makeCacheDescription( id );
        vector<uint8> bytes;
        if ( cache->tryGet( Hash::compute( description, TextCase::Exact ), description, bytes ) == false )
            return nullopt;
        return ShaderMessageText::decode( id, bytes );
    }

    uint64 ShaderCompiler::getToolchainDigest()
    {
        static const uint64 s_toolchainDigest = []
        {
            // SPIR-V 타깃 환경(-fspv-target-env)은 Vulkan 요구 판이다.
            constexpr uint32 kVulkanTargetVersion = constant::render::kVulkanRequiredMajor * 1000 + constant::render::kVulkanRequiredMinor;
            // WebGPU 의 바인딩 시프트는 DXC 인자인데 코드 지문이 보는 파일 밖(ShaderBindingSlots.h)에 있어 따로 섞는다. Vulkan · GL 의 시프트는 binding_slots.h 라 소스 해시가 본다.
            namespace wgpu      = shaderslot::wgpu;
            const uint64 digest = Hasher{}
                                      .add( ShaderCompilerInternal::makeToolchainDigest( CookCodeDigest::find( CookerID::Shader ), kVulkanTargetVersion, CookCodeDigest::getShaderCompilerVersion() ) )
                                      .add( wgpu::kTShift )
                                      .add( wgpu::kSShift )
                                      .add( wgpu::kUShift )
                                      .finish();
            // 경고 목록을 좁히면 받아 준 경고로 캐시에 든 바이트코드도 다시 컴파일해야 한다. 목록을 못 읽으면 컴파일이 모두 실패하므로 섞을 값이 없어도 된다.
            const expected<ShaderWarningPolicy>& policy = ShaderCompilerInternal::getWarningPolicy();
            return policy.has_value() ? Hasher{}.add( digest ).add( policy->computeHash() ).finish() : digest;
        }();
        return s_toolchainDigest;
    }

    string ShaderWarningPolicy::findDisallowedWarnings( string_view compilerText ) const
    {
        string disallowed;
        for ( const string_view line : StringUtil::split( compilerText, "\n" ) )
        {
            // DXC 는 `파일:줄:칸: warning: 글 [-W이름]`, FXC 는 `파일(줄,칸): warning X3206: 글`, Tint 는 `파일:줄:칸 warning: 글`(위치가 없으면 `warning: 글`)이다.
            const bool bWarning = line.find( ": warning" ) != string_view::npos || line.find( " warning:" ) != string_view::npos || StringUtil::startsWith( line, "warning:" );
            if ( bWarning == false )
                continue;
            const bool bAllowed = ContainerUtil::containsIf( _listAllowed, [line]( const ShaderAllowedWarning& allowed )
            {
                return line.find( allowed._pattern ) != string_view::npos;
            } );
            if ( bAllowed )
                continue;
            disallowed.append( line );
            disallowed.append( "\n" );
        }
        return disallowed;
    }

    uint64 ShaderWarningPolicy::computeHash() const
    {
        Hasher hasher;
        hasher.add( static_cast<uint32>( _listAllowed.size() ) );
        for ( const ShaderAllowedWarning& allowed : _listAllowed )
        {
            hasher.add( allowed._pattern, TextCase::Exact );
        }
        return hasher.finish();
    }

    void ShaderWarningPolicy::validate( ValidationContext& context ) const
    {
        for ( const ShaderAllowedWarning& allowed : _listAllowed )
        {
            if ( allowed._pattern.empty() || allowed._reason.empty() )
            {
                context.addError( "ShaderWarningPolicy.Invalid", "every _listAllowed entry needs a _pattern and a _reason" );
                return;
            }
        }
    }

    vector<optional<uint64>> ShaderCompiler::findCurrentBytecodeHashes( const vector<ShaderCompileDesc>& listDesc )
    {
        using Internal = ShaderCompilerInternal;
        vector<optional<uint64>>          listHash( listDesc.size() );
        ShaderCompileSession              session{ engine::EngineScopeUtil::getSubsystem<AssetPaths>() };
        const expected<DerivedDataCache>& cache = Internal::getDerivedDataCache();
        if ( session.getResolver() == nullptr || cache.has_value() == false )
            return listHash;
        vector<optional<Internal::CompileAction>> listAction( listDesc.size() );
        const Internal::ActionJob                 actionJob{ &listDesc, &session };
        EngineThreadAccess::parallelFor( span<optional<Internal::CompileAction>>( listAction ), ParallelSchedule::serialBelow( 1 ), actionJob );
        const vector<uint32> listOrder = Internal::makeGroupedOrder( listDesc );
        for ( size_t begin = 0; begin < listOrder.size(); )
        {
            const size_t           end = Internal::findGroupEnd( listDesc, listOrder, begin );
            Internal::LoadedRecord source;
            for ( size_t index = begin; index < end && source._description.empty(); ++index )
            {
                const optional<Internal::CompileAction>& action = listAction[listOrder[index]];
                if ( action.has_value() && action->_bUseCache )
                    source = Internal::findSourceRecord( *cache, listDesc[listOrder[index]], *action, session );
            }
            for ( ; begin < end; ++begin )
            {
                const uint32 request = listOrder[begin];
                if ( listAction[request].has_value() )
                    listHash[request] = Internal::findCurrentHash( *cache, source, *listAction[request], session );
            }
        }
        return listHash;
    }

    bool ShaderCompiler::isResultCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& requestDesc, ShaderCompileSession& session )
    {
        using Internal = ShaderCompilerInternal;
        if ( result._record._listInput.empty() || requestDesc._enginePolicy.has_value() == false )
            return false;
        // 소스 내용은 동작 키에만 들고 기록의 입력이 따로 본다 — 여기서는 작업 키의 값만 있으면 된다.
        return session.isRecordFresh( result._record, Internal::makeCompileAction( Internal::makeFullDesc( requestDesc ), 0 )._jobDesc );
    }

    ShaderCompileResult ShaderCompiler::loadCompiled( const ShaderCompileDesc& requestDesc, ShaderCompileSession& session )
    {
        using Internal = ShaderCompilerInternal;
        ShaderCompileResult              result{};
        expected<Internal::CompileSetup> opened = Internal::makeCompileSetup( requestDesc, &session, FailureLog::Log );
        if ( opened.has_value() == false )
        {
            Internal::setError( opened.error(), result );
            return result;
        }
        if ( Internal::tryLoadCached( *opened, &session, result ) )
        {
            result._bSuccess = true;
            return result;
        }
        result = ShaderCompileResult{};
        if ( opened->_action._bUseCache )
        {
            const Internal::LoadedRecord source = Internal::findSourceRecord( *opened->_pCache, opened->_call._desc, opened->_action, session );
            if ( Internal::tryLoadFromSourceRecord( *opened, source, result ) )
            {
                if ( opened->_pCache->writeRecord( opened->_action._actionKey, result._record ) == false )
                    SW_LOG_WARNING_ID( "ShaderCompiler.CouldNotWriteShader", "Could not write the shader DDC entry or record of key %#", opened->_action._actionKey );
                return result;
            }
        }
        result               = ShaderCompileResult{};
        result._bNotBaked    = true;
        result._errorMessage = "The shader is not baked for its current source - a run does not compile. Bake it: App --cook-shaders -cook-development-shaders (a variant that bake leaves out: a separate run with -shader-request-dir=build/Cache/ShaderRequests), or press Ctrl+F8 in the editor";
        return result;
    }

    ShaderCompileResult ShaderCompiler::compileHLSL( const ShaderCompileKey& /*key*/, const ShaderCompileDesc& requestDesc, ShaderCompileClaims* pClaims, ShaderCompileSession* pSession )
    {
        using Internal = ShaderCompilerInternal;
        ShaderCompileResult result{};
        // 빠른 길: 세션의 표로 DDC 적중만 본다. 소스 풀기 · include 읽기 · 입력 해시가 세션에서 한 번씩이라 같은 헤더를 쓰는 요청마다 되풀이하지 않는다.
        // 못 풀거나 빗나가면 아래 느린 길이 디스크를 새로 보고 컴파일한다 — 컴파일 결과의 기록은 세션이 든 낡은 include 글이 아니라 지금 파일로 쓴다.
        if ( pSession != nullptr )
        {
            expected<Internal::CompileSetup> quick = Internal::makeCompileSetup( requestDesc, pSession, FailureLog::Quiet );
            if ( quick.has_value() && Internal::tryLoadCached( *quick, pSession, result ) )
            {
                result._bSuccess = true;
                return result;
            }
            result = ShaderCompileResult{};
        }
        expected<Internal::CompileSetup> opened = Internal::makeCompileSetup( requestDesc, nullptr, FailureLog::Log );
        if ( opened.has_value() == false )
        {
            Internal::setError( opened.error(), result );
            return result;
        }
        optional<Internal::PendingCompile> pending = Internal::prepare( std::move( *opened ), nullptr, result );
        if ( pending.has_value() == false )
            return result;
        const bool bShared = pClaims != nullptr && pending->_sourceKey._key != 0 && pending->_setup._action._bUseCache;
        if ( bShared == false )
        {
            Internal::compilePending( *pending, result );
            return result;
        }
        // 맡은 뒤 한 번 더 찾는다 — 앞서 맡은 스레드가 이 글을 막 컴파일했을 수 있다.
        const ShaderCompileClaims::ScopedShaderCompileClaim claim{ *pClaims, pending->_sourceKey._key };
        if ( Internal::tryLoadBytecodeByText( *pending->_setup._pCache, pending->_sourceKey, result._bytecode ) )
        {
            result._bSuccess = true;
            Internal::writeSharedRecord( *pending, ContentHash::computeBytesHash( result._bytecode ), result );
            return result;
        }
        Internal::compilePending( *pending, result );
        return result;
    }

    vector<ShaderCompileResult> ShaderCompiler::compileBatch( const ShaderCompileKey& key, const vector<ShaderCompileDesc>& listDesc, ShaderRecordScope recordScope )
    {
        // 결과를 그대로 두는 변환이다 — 칸 쓰기는 값을 바꿔 두는 `compileBatch<TValue>` 하나가 맡는다.
        return compileBatch<ShaderCompileResult>( key, listDesc, recordScope, SW_DELEGATE_FUNCTION( ShaderCompileTransform<ShaderCompileResult>, &ShaderCompilerInternal::copyResult ) );
    }

    void ShaderCompiler::runBatch( const vector<ShaderCompileDesc>& listDesc, ShaderRecordScope recordScope, const SlotWriteDelegate& writeSlot )
    {
        using Internal = ShaderCompilerInternal;
        ShaderCompileSession session{ engine::EngineScopeUtil::getSubsystem<AssetPaths>() };
        const vector<uint32> listOrder = Internal::makeGroupedOrder( listDesc );
        for ( size_t begin = 0; begin < listOrder.size(); )
        {
            size_t end = begin;
            while ( end < listOrder.size() && end - begin < Internal::BatchChunk::kChunkSize )
            {
                end = Internal::findGroupEnd( listDesc, listOrder, end );
            }
            Internal::BatchChunk chunk{ listDesc, listOrder, begin, end, recordScope, session, writeSlot };
            chunk.run();
            begin = end;
        }
    }

    void* ShaderCompiler::findDXCCreateInstance()
    {
#if defined( SW_HAS_DXC_API )
        static void* const s_pCreateInstance = ShaderCompilerInternal::loadDXCCreateInstance();
        return s_pCreateInstance;
#else
        return nullptr;
#endif
    }
} // namespace sw
