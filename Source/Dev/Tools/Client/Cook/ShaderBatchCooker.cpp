/**
 * @file ShaderBatchCooker.cpp
 * @brief 오프라인 쿠킹의 정책입니다. 요청 모두를 네 RHI 포맷으로 쿠킹하고 리플렉션 매니페스트를 씁니다.
 * @details 셰이더 하나를 컴파일하는 법(`ShaderCompiler::compileBatch`)과 이름 짓기, 최신 판정은 `Shader/Compile` 의 메커니즘이고,
 *          "무엇을 쿠킹하는가"는 파이프라인 XML 과 패스 종류를 아는 렌더러의 지식입니다. 그래서 이 파일은
 *          DevTools(`Dev/Tools/Client/Cook`)에 있고 `Shader/` 는 `Renderer/` 를 include 하지 않습니다.
 *
 *          쿠킹은 "깨끗하다" 를 거짓으로 답하지 않는다(`ShaderCookSummary::isClean` 이 `App --cook-shaders` 의 종료 코드를 정한다).
 *          소스가 없거나 `shaders` 폴더 밖인 요청 · 읽지 못한 바이너리 · 쓰지 못한 매니페스트 · 지우지 못한 옛 바이너리는 모두 실패로 센다. 조용히 건너뛰는 갈래를 두면 요청이 어긋난 채 종료 코드 0 이 된다.
 *          요청이 만들지 않는 바이너리는 쿠커가 지운다(`removeUnlistedFiles`). 이 쿠킹은 요청을 모두 훑어 매니페스트를 새로 쓰므로 매니페스트 밖의 바이너리는 옛 퍼뮤테이션 해시나 사라진 셰이더의 것이다.
 *
 *          컴파일 · 리플렉션은 병렬이고 합치기는 직렬이다. 요청 × 포맷 작업은 계획(직렬) → 컴파일 · 리플렉션(병렬, 작업마다 자기 결과 칸에만 쓴다) → 합치기(직렬, 요청 순서)로 돈다.
 *          매니페스트 합치기 · 카운터 · 실패 소스 기록 · 매니페스트 쓰기는 직렬로 돌 때와 같은 순서라 산출물은 바이트 단위로 같다. 언리얼의 셰이더 컴파일 워커도 컴파일은 워커에서 하고 결과 병합은 한 스레드에서 한다.
 */
#include "pch.h"

#include "Dev/Tools/Client/Cook/ShaderBatchCooker.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Client/Cook/ShaderCookRequestCollector.h"
#include "Dev/Tools/Material/MaterialGraphCooker.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/PathRemovalType.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHITextureParameter.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingValidator.h"
#include "Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderBackendRunResult.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/System/Config/ConfigReader.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief `cookAllShaders` 의 단계들과 단계 사이에 넘기는 쿠킹 상태입니다. 쿠킹은 명시한 굽기라 컴파일 증표(`ShaderCompileKey`)를 여기서 낸다. */
        struct ShaderBatchCookerInternal : private PassKeyAccess<ShaderCompileKey>
        {
            /** @brief 쿠킹 한 번의 누적 상태입니다. 병렬 구간에서는 읽기만 하고(`_resolver`), 나머지는 직렬 단계가 씁니다. */
            struct CookState
            {
                ShaderCookSummary _summary{};
                /** @brief 소스 · include 해석기입니다 — 컴파일러와 같은 규칙으로 계획과 컴파일이 함께 쓴다(쿠킹 시작 때 한 번 만든다). */
                optional<ShaderSourceResolver> _resolver;
                /** @brief 쿠킹 출력의 루트(`--cooked-dir`)입니다. 바이너리는 `<여기>/<domain>/shaders/bin/<rhi>` 에 쓴다 — 씬 · 프리팹 쿠킹본과 같은 스테이징이다. */
                AbsolutePath _cookedDir;
                /**
                 * @brief 리플렉션은 RHI 폴더마다 파일 하나로 모은다. 셰이더마다 사이드카를 두면 팩 엔트리와
                 *        압축 해제가 셰이더 수만큼 늘어난다(상용 엔진의 셰이더 라이브러리와 같은 이유).
                 */
                unordered_map<string, ShaderReflectionLibrary::EntryMap> _mapManifest;
                /** @brief 쿠킹 시작(이 쿠킹을 부른 스레드 — 게임 · 헤드리스 주 스레드)에 뜬 엔진 설정 사본입니다. 병렬 구간은 이것만 본다. */
                ShaderEnginePolicy _enginePolicy;

                explicit CookState( const ShaderEnginePolicy& enginePolicy )
                    : _enginePolicy{ enginePolicy }
                {
                }
            };

            /**
             * @brief 패스 셰이더가 읽는 엔진 역할(`g_<Role>Index`)을 요청의 계약(`ShaderCookRequest::_readableRoleMask`)과 대조해 밖의 역할 수를 셉니다(로그를 남긴다).
             * @details 계약 밖 역할은 그래프가 그 칸에 텍스처를 걸지 않아 셰이더가 무효 번호를 읽는다 — 런타임 PSO 검사(`FramePSOManager`)와 같은 규칙을 쿠킹에서 먼저 본다(언리얼은 셰이더 파라미터
             *          구조체가 곧 바인딩이라 어긋나면 컴파일이 깨진다). 쓰임을 모르는 리플렉션(SPIR-V · GLSL)은 변수가 `Unknown` 이라 건너뛴다 — DX 형식의 쿠킹이 잡는다. 여러 워커가 부른다(읽기만 한다).
             */
            static uint32 countRolesOutsideContract( const ShaderReflectionData& reflection, uint64 readableRoleMask, string_view binaryPath )
            {
                if ( readableRoleMask == RenderPassTypeInfo::kAnyRoleMask )
                    return 0;
                uint32 count{ 0 };
                for ( const ShaderBufferInfo& buffer : reflection._listConstantBuffer )
                {
                    for ( const ShaderVariableInfo& variable : buffer._listVariable )
                    {
                        EngineTextureRole role       = EngineTextureRole::Invalid;
                        const bool        bReadsRole = variable._usage == ShaderVariableUsage::Used && RenderPassInputSignature::tryParseRoleIndexVariable( variable._name, role );
                        if ( bReadsRole == false || ( ( readableRoleMask >> static_cast<uint32>( role ) ) & 1u ) != 0 )
                            continue;
                        SW_LOG_ERROR_ID( "ShaderCooker.PassReadsRoleOutsideContract",
                                         "%#: the pass shader reads engine role '%#' (%#) outside the input contract of the pass types that use it - the graph binds no texture there; add the role to the contract "
                                         "(RenderPassTypeInfo) and the pipeline inputs",
                                         binaryPath, RenderPassInputSignature::getEngineTextureRoleName( role ), variable._name.c_str() );
                        ++count;
                    }
                }
                return count;
            }

            /**
             * @brief 컴퓨트 그룹 스레드 수(리플렉션 numthreads 의 곱)가 장치 하한(`RHICapabilities::kMinComputeWorkGroupInvocations`)을 넘으면 오류를 남기고 1 입니다.
             * @details 장치 고르기는 하한만 보므로, 하한을 넘는 셰이더는 받은 장치에서 PSO 를 만들지 못한다. 쿠킹에서 막아 그 틈을 없앤다. 여러 워커가 부른다(읽기만 한다).
             */
            static uint32 countGroupSizeOverFloor( const ShaderReflectionData& reflection, string_view binaryPath )
            {
                const RHIThreadGroupSize& groupSize   = reflection._groupSize;
                const uint64              threadCount = static_cast<uint64>( groupSize._x ) * groupSize._y * groupSize._z; // uint32 곱은 넘친다. 컴퓨트가 아니면 0 이다
                if ( threadCount <= RHICapabilities::kMinComputeWorkGroupInvocations )
                    return 0;
                SW_LOG_ERROR_ID( "ShaderCooker.GroupSizeOverFloor", "%#: the compute group is %#x%#x%# = %# threads, over the device floor %# (RHICapabilities::kMinComputeWorkGroupInvocations) - lower numthreads",
                                 binaryPath, groupSize._x, groupSize._y, groupSize._z, threadCount, RHICapabilities::kMinComputeWorkGroupInvocations );
                return 1;
            }

            /** @brief 요청 하나를 포맷 하나로 쿠킹하는 작업의 입력입니다. 계획 단계(직렬)가 채우고, 병렬 구간에서는 읽기만 합니다. */
            struct FormatTask
            {
                const ShaderCookRequest* _pRequest{ nullptr };
                ShaderSourceID           _source;
                string                   _normPath; ///< 소스의 절대 경로(로그)
                AbsolutePath             _outDir;
                string                   _fileName;
                AbsolutePath             _outPath;
                RHIBackend               _format{ RHIBackend::DirectX11 };
            };

            /** @brief define 목록을 "이름=값" 글 배열로 씁니다(컴파일 계획의 엔진 · 형식 · 요청 define). */
            static void writeDefineArray( JSONWriter& writer, const vector<ShaderMacroDefine>& listDefine )
            {
                writer.beginArray();
                for ( const ShaderMacroDefine& define : listDefine )
                {
                    writer.valueString( define.makeText() );
                }
                writer.endArray();
            }

            /** @brief 작업 하나의 결과 칸입니다. 작업마다 자기 칸에만 쓰고(공유 상태를 건드리지 않는다), 합치는 일은 요청 순서대로 직렬로 합니다. */
            struct FormatResult
            {
                shared_ptr<const ShaderReflectionData> _pReflection;         ///< 바이너리의 리플렉션. 바이트가 같은 바이너리는 한 벌을 함께 쓴다
                Duration                               _reflect{};           ///< 리플렉션 · 계약 검사에 쓴 시간
                uint64                                 _bytecodeHash{ 0 };   ///< 컴파일한 바이트코드의 해시(실패면 0)
                uint32                                 _violationCount{ 0 }; ///< 계약 검사가 센 위반 수(매니페스트에 넣을 때만 더한다)
                bool                                   _bCooked{ false };    ///< 낡아서 새로 컴파일해 썼다
                bool                                   _bCompileFailed{ false };
                bool                                   _bUnreadable{ false }; ///< 컴파일은 성공(또는 최신)인데 리플렉션을 읽지 못했다
            };

            /**
             * @brief 쿠킹 한 번 동안 바이트코드(내용 해시)마다 뽑은 리플렉션입니다 — 변형 대부분은 바이트코드가 같아(엔진 DX12 19,739 개의 서로 다른 바이트코드 2,880 개) 변형마다 리플렉터를 띄우지 않습니다.
             */
            class ReflectionMemo
            {
            public:
                struct Entry
                {
                    shared_ptr<const ShaderReflectionData> _pReflection; ///< 리플렉션을 읽지 못했으면 nullptr
                    uint32                                 _violationCount{ 0 };
                };

                /** @brief 바이트코드의 리플렉션과 계약 위반 수입니다. 처음 본 바이트면 뽑습니다(두 워커가 함께 뽑아도 먼저 넣은 것을 둘 다 쓴다). 여러 워커가 부른다. */
                Entry read( const ShaderCompileResult& compileResult, RHIBackend format, const ShaderSourceID& source, string_view binaryPath )
                {
                    const uint64 key = Hash::compute<HashAlgorithm::Local>( compileResult._record._outputHash, format );
                    {
                        scoped_lock<mutex> lock{ _mutex };
                        const auto         iter = _mapEntry.find( key );
                        if ( iter != _mapEntry.end() )
                            return iter->second;
                    }
                    Entry                          entry;
                    expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( compileResult._bytecode, format );
                    if ( reflected.has_value() )
                    {
                        // 쿠킹된 바이너리를 계약과 대조한다. 셰이더 헤더와 백엔드 상수가 한쪽만 바뀌면 여기서 이름과 숫자로 드러난다.
                        entry._violationCount = ShaderBindingValidator::validate( *reflected, format, source.str(), binaryPath ) + countGroupSizeOverFloor( *reflected, binaryPath );
                        // 모든 목표 장치가 주는 groupshared 만 쓴다. 넘는 셰이더는 모바일 · 웹에서 PSO 가 서지 않으므로 굽기에서 막는다(장치 고르기도 같은 값을 요구한다).
                        if ( reflected->_groupSharedBytes > RHIDeviceLimits::kMinComputeSharedMemoryBytes )
                        {
                            SW_LOG_ERROR_ID( "ShaderCooker.GroupSharedOverFloor", "%#: groupshared memory is %# bytes - every target device guarantees only %#", binaryPath,
                                             reflected->_groupSharedBytes, RHIDeviceLimits::kMinComputeSharedMemoryBytes );
                            ++entry._violationCount;
                        }
                        entry._pReflection = sw::make_shared<const ShaderReflectionData>( std::move( *reflected ) );
                    }
                    else
                    {
                        SW_LOG_ERROR_ID( "ShaderCooker.ReflectionFailed", "Shader reflection failed for %#: %#", binaryPath, reflected.error() );
                    }
                    scoped_lock<mutex> lock{ _mutex };
                    return _mapEntry.emplace( key, std::move( entry ) ).first->second;
                }

            private:
                mutex                        _mutex;
                unordered_map<uint64, Entry> _mapEntry; ///< 바이트코드 해시에 형식을 섞은 값 → 리플렉션
            };

            /**
             * @brief 컴파일 결과 @p compileResult 를 @p outputPath 에 둡니다. 이미 같은 내용이면 다시 쓰지 않습니다(@p outbWritten 은 새로 썼는지).
             * @param desc 그 결과의 컴파일 요청(로그)
             * @return 컴파일이 성공했고 파일이 그 바이트이면 true 입니다. 실패는 로그로 남습니다.
             */
            [[nodiscard]] static bool writeBinary( const ShaderCompileDesc& desc, const ShaderCompileResult& compileResult, const AbsolutePath& outputPath, bool& outbWritten )
            {
                outbWritten = false;
                if ( compileResult._bSuccess == false || compileResult._bytecode.empty() )
                {
                    SW_LOG_WARNING_ID( "ShaderCooker.FailedCompileShader", "Failed to compile shader '%#' [%#] for %#: %#", desc._source.c_str(), desc._entryPoint, ShaderCooker::getSubfolderForFormat( desc._targetFormat ),
                                       compileResult._errorMessage.c_str() );
                    return false;
                }

                // 무변경 재쿠킹이 파일을 건드리지 않는다 — 내용 해시는 도장(크기 · 시각)이 그대로면 파일을 다시 읽지 않는다.
                const expected<uint64> existingHash = FileUtil::isRegularFile( outputPath ) ? ContentHash::computeFile( outputPath ) : expected<uint64>{ uint64{ 0 } };
                if ( existingHash.has_value() && *existingHash == compileResult._record._outputHash ) // 읽지 못한 옛 파일은 다시 쓴다
                    return true;
                if ( FileUtil::writeFile( outputPath, compileResult._bytecode ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ShaderCooker.FailedWriteCookedBytecode", "Failed to write cooked bytecode to %#", outputPath.str() );
                    return false;
                }
                SW_LOG_INFO_ID( "ShaderCooker.CookedShaderUBytes", "Cooked shader '%#' [%#] -> '%#' (%# bytes)", desc._source.c_str(), desc._entryPoint, outputPath.str(),
                                static_cast<uint64>( compileResult._bytecode.size() ) );
                outbWritten = true;
                return true;
            }

            /**
             * @brief 쿠킹 한 번의 묶음 컴파일 결과를 사슬마다 작업 결과로 바꿉니다(`ShaderCompiler::compileBatch` 의 변환 — 워커에서 동시에 불린다). 컴파일 요청 하나가 사슬(같은 바이너리 파일을 만드는 작업의 묶음) 하나라 두 스레드가 한 파일을 쓰지 않습니다.
             *        반환값은 compileBatch 가 사슬 칸에 둔다 — 이 형식은 결과 칸을 쥐지 않는다.
             * @details `ContentHash` · `writeBinary` · `ShaderReflectionData::reflect` · `ShaderBindingValidator::validate` 가 스레드 안전해야 하고,
             *          그 확인은 각 함수의 주석에 있다.
             */
            struct BatchReceiver
            {
                const vector<FormatTask>*        _pListTask{ nullptr };
                const vector<vector<uint32>>*    _pListChain{ nullptr };
                const vector<ShaderCompileDesc>* _pListDesc{ nullptr }; ///< 사슬과 짝
                ReflectionMemo                   _reflectionMemo{};

                /** @brief 사슬 @p chainIndex 의 컴파일 결과로 사슬의 첫 작업 결과를 만듭니다(바이너리를 쓰고 리플렉션을 뽑는다). 나머지(중복 요청)는 묶음 뒤에 실패만 함께 센다. */
                FormatResult finishChain( uint32 chainIndex, const ShaderCompileResult& compileResult )
                {
                    const FormatTask&        task = ( *_pListTask )[( *_pListChain )[chainIndex].front()];
                    const ShaderCompileDesc& desc = ( *_pListDesc )[chainIndex];
                    FormatResult             outResult;
                    // 최신 판정은 컴파일의 쿠킹 기록 하나다 — 기록의 입력(소스 · 연 헤더 · 없던 앞자리 후보)과 도구가 그대로면 DDC 적중이라 컴파일러를 타지 않고, 파일은 내용이 다를 때만 쓴다.
                    outResult._bCompileFailed = writeBinary( desc, compileResult, task._outPath, outResult._bCooked ) == false;
                    if ( outResult._bCompileFailed )
                        return outResult;
                    outResult._bytecodeHash = compileResult._record._outputHash;

                    // 새로 쿠킹했든 이미 최신이든 리플렉션은 항상 그 바이트에서 뽑는다 — 이전 매니페스트에서 가져오지 않는다.
                    // 리플렉션이 빠지면 런타임이 조용히 폴백하고, 배포 빌드에서는 그대로 실패한다.
                    // 리플렉션을 읽지 못한 바이너리는 런타임이 빈 레이아웃으로 읽는다 — 읽지 못한 것으로 세어 쿠킹을 실패시킨다.
                    const Stopwatch       reflectWatch;
                    ReflectionMemo::Entry entry = _reflectionMemo.read( compileResult, task._format, task._source, task._outPath.str() );
                    outResult._bUnreadable      = entry._pReflection == nullptr;
                    outResult._violationCount   = entry._violationCount;
                    // 역할 계약은 요청마다다(같은 바이트코드라도 요청을 낸 패스 종류가 다르다) — 바이트코드 기억 밖에서 센다.
                    if ( entry._pReflection != nullptr )
                        outResult._violationCount += countRolesOutsideContract( *entry._pReflection, task._pRequest->_readableRoleMask, task._outPath.str() );
                    outResult._pReflection = std::move( entry._pReflection );
                    outResult._reflect     = reflectWatch.getElapsed();
                    return outResult;
                }
            };

            /** @brief 쿠커 폴더 @p binFolder 에서 @p manifest 에 없는 파일(바이너리 · 옛 스탬프)을 지우고 수를 @p inoutRemovedCount 에 더합니다. 하나라도 못 지우면 false 입니다(그 파일이 남아 판정이 진다). */
            [[nodiscard]] static bool removeUnlistedFiles( const AbsolutePath& binFolder, const ShaderReflectionLibrary::EntryMap& manifest, uint32& inoutRemovedCount )
            {
                // 매니페스트를 방금 쓴 폴더다 — 목록을 못 읽으면 옛 바이너리가 남아 배포 팩에 실리므로 실패로 센다.
                vector<AbsolutePath> listFile;
                if ( FileUtil::collectFiles( binFolder, "", listFile, ScanDepth::TopOnly ) == false )
                {
                    SW_LOG_ERROR_ID( "ShaderCooker.CouldNotListBinaries", "옛 셰이더 바이너리를 지우려고 폴더를 훑지 못했다: %#", binFolder.str() );
                    return false;
                }
                vector<AbsolutePath> listStale;
                for ( const AbsolutePath& filePath : listFile )
                {
                    const string fileName{ PathUtil::getFileNamePart( filePath.str() ) };
                    if ( fileName == ShaderReflectionLibrary::getManifestFileName() || ContainerUtil::contains( manifest, fileName ) )
                        continue;
                    listStale.push_back( filePath );
                }
                // 옛 바이너리는 수천 개일 수 있어 한꺼번에 병렬로 지운다
                vector<uint8> listRemoved;
                inoutRemovedCount += engine::PathRemovalUtil::removePaths( listStale, engine::PathRemovalType::File, listRemoved );
                bool bAllRemoved = true;
                for ( size_t index = 0; index < listStale.size(); ++index )
                {
                    if ( listRemoved[index] == SW_TRUE )
                    {
                        SW_LOG_INFO_ID( "ShaderCooker.RemovedShaderBinaryNo", "Removed a shader binary no cook request makes: %#", listStale[index].str() );
                    }
                    else
                    {
                        SW_LOG_ERROR_ID( "ShaderCooker.CouldNotRemoveStale", "Could not remove the stale shader binary: %#", listStale[index].str() );
                        bAllRemoved = false;
                    }
                }
                return bAllRemoved;
            }

            /**
             * @brief 도메인 하나의 쿠킹본 폴더 @p binFolder 를 판정합니다 — 바이너리마다 그것을 만드는 요청의 컴파일 기록이 지금도 새것이고 내용이 기록과 같은지, 매니페스트가 모두 덮는지,
             *        요청의 소스마다 바이너리가 하나라도 있는지.
             * @param mapRequest 그 폴더의 바이너리 파일 이름 → 요청
             */
            static void validateBinaryFolder( const AbsolutePath& binFolder, string_view label, const unordered_map<string, const ShaderCookRequest*>& mapRequest, const unordered_map<const ShaderCookRequest*, uint64>& mapBytecodeHash,
                                              vector<string>& outListProblem )
            {
                vector<AbsolutePath> listFile;
                if ( FileUtil::isFolder( binFolder ) == false || FileUtil::collectFiles( binFolder, "", listFile, ScanDepth::TopOnly ) == false )
                {
                    StringBuilder<>::emplaceFormatTo( outListProblem, "%#: no binary folder, or its files could not all be listed (never cooked?)", label );
                    return;
                }
                const AbsolutePath                manifestPath = binFolder.join( ShaderReflectionLibrary::getManifestFileName() );
                ShaderReflectionLibrary::EntryMap mapManifest;
                if ( FileUtil::isRegularFile( manifestPath ) == false || ShaderReflectionLibrary::loadManifestFile( manifestPath, mapManifest ) == false )
                {
                    StringBuilder<>::emplaceFormatTo( outListProblem, "%#: no readable reflection manifest - cook again", label );
                    return;
                }
                unordered_set<string> uniqueCookedSource;
                for ( const AbsolutePath& filePath : listFile )
                {
                    const string fileName{ PathUtil::getFileNamePart( filePath.str() ) };
                    if ( fileName == ShaderReflectionLibrary::getManifestFileName() )
                        continue;
                    const auto requestIt = mapRequest.find( fileName );
                    if ( requestIt == mapRequest.end() )
                    {
                        StringBuilder<>::emplaceFormatTo( outListProblem, "%#: '%#' is made by no cook request", label, fileName );
                        continue;
                    }
                    const ShaderCookRequest& request = *requestIt->second;
                    uniqueCookedSource.insert( request._shaderPath );
                    // 리플렉션 없이 바인딩한 DX12 가 DEVICE_HUNG 으로 죽었다 — 매니페스트 키는 바이너리 파일 이름이다.
                    if ( ContainerUtil::contains( mapManifest, fileName ) == false )
                        StringBuilder<>::emplaceFormatTo( outListProblem, "%#: the manifest misses '%#' - cook again", label, fileName );
                    const auto hashIt = mapBytecodeHash.find( &request );
                    if ( hashIt == mapBytecodeHash.end() )
                    {
                        StringBuilder<>::emplaceFormatTo( outListProblem, "%#: '%#' (%#) was not cooked again after its source, a header or the toolchain changed", label, fileName, request._shaderPath );
                        continue;
                    }
                    const expected<uint64> fileHash = ContentHash::computeFile( filePath );
                    if ( fileHash.has_value() == false || *fileHash != hashIt->second )
                        StringBuilder<>::emplaceFormatTo( outListProblem, "%#: '%#' is not the bytecode of its compile record (or cannot be read) - cook again", label, fileName );
                }
                unordered_set<string> uniqueMissingSource;
                for ( const auto& [fileName, pRequest] : mapRequest )
                {
                    if ( ContainerUtil::contains( uniqueCookedSource, pRequest->_shaderPath ) == false && uniqueMissingSource.insert( pRequest->_shaderPath ).second )
                        StringBuilder<>::emplaceFormatTo( outListProblem, "%#: '%#' was never cooked", label, pRequest->_shaderPath );
                }
            }

            /** @brief 요청 하나 × 형식 하나의 바이너리 자리입니다 — 스테이징 루트 기준 폴더(`<도메인>/shaders/bin/<rhi>`)와 파일 이름. */
            struct BinarySlot
            {
                string _binFolder;
                string _fileName;
            };

            /**
             * @brief 요청 @p request 가 형식 @p format 으로 만드는 바이너리의 자리입니다. 그 형식의 백엔드가 이 바이너리를 쓰는 PSO 를 만들지 못하면 없음입니다
             *        (WebGPU 의 헐 · 도메인 · 지오메트리, GL · WebGPU 의 변위 머티리얼 — `ShaderCookRequest::canCreatePipeline`).
             * @details 굽기(`planRequest`), 팩 쿠커에 넘기는 요청 바이너리 목록(`collectRequestedBinaries`), shader-syntax-check 의 컴파일 계획(`writeCompilePlan`)이 이 규칙 하나를 쓴다.
             */
            static optional<BinarySlot> findBinarySlot( const ShaderCookRequest& request, RHIBackend format )
            {
                if ( request.canCreatePipeline( format ) == false )
                    return nullopt;
                const ShaderSourceID source{ request._shaderPath };
                optional<BinarySlot> slot{ std::in_place };
                slot->_binFolder = ShaderBinaryLocation::make( source, format )->_binFolder;
                slot->_fileName  = ShaderCooker::computeBinaryFileName( source.getStemLower(), request._stage, request._entryPoint, request._permutationHash, ShaderCooker::getExtensionForFormat( format ) );
                return slot;
            }

            /**
             * @brief 요청 하나를 모든 포맷의 작업으로 풀어 `outListTask` 에 더합니다. 소스 파일이 없거나 `shaders` 폴더 밖이면 쿠킹할 수 없으므로 실패로 셉니다(요청은 에셋이 만든 것이라 소스가 있어야 한다).
             */
            static void planRequest( const ShaderCookRequest& request, const vector<RHIBackend>& listTargetFormat, CookState& inoutState, vector<FormatTask>& outListTask )
            {
                // 소스는 컴파일러와 같은 해석기로 푼다. 출력은 쿠킹 스테이징의 같은 상대 자리다 — 런타임이 팩에서 읽는 자리와 같은 규칙 하나(`ShaderBinaryLocation`)로 정한다.
                const ShaderSourceID               source{ request._shaderPath };
                const expected<ShaderCompileInput> input = inoutState._resolver->resolve( source );
                if ( input.has_value() == false )
                {
                    ++inoutState._summary._failedCount;
                    SW_LOG_ERROR_ID( "ShaderCooker.ShaderCookRequestCannot", "Shader cook request cannot be resolved (%#): %#", request._entryPoint, input.error() );
                    return;
                }
                for ( RHIBackend backend : listTargetFormat )
                {
                    const optional<BinarySlot> slot = findBinarySlot( request, backend );
                    if ( slot.has_value() == false )
                        continue; // 이 형식의 백엔드는 이 바이너리를 쓰는 PSO 를 만들지 않는다
                    FormatTask task;
                    task._pRequest = &request;
                    task._source   = source;
                    task._normPath = input->_source.str();
                    task._format   = backend;
                    task._outDir   = inoutState._cookedDir.join( slot->_binFolder );
                    task._fileName = slot->_fileName;
                    task._outPath  = task._outDir.join( task._fileName );
                    outListTask.push_back( std::move( task ) );
                }
            }

            /**
             * @brief 작업들을 병렬로 쿠킹하고 결과를 `outListResult` 에 작업 순서대로 담습니다(합치기는 `mergeResults`).
             * @details 같은 바이너리 파일(경로를 소문자로 맞춘 것 — 윈도우는 대소문자를 가리지 않는다)을 만드는 작업은 한 사슬로 묶어 직렬 쿠킹의 순서대로 한 스레드가 돕니다.
             *          퍼뮤테이션 해시가 파일 이름에 들어가 요청마다 파일이 갈리지만, `cookRequests` 는 중복 요청을 받을 수 있어(`collectAllRequests` 만 걸러 준다) 사슬로 막는다.
             *          출력 폴더는 병렬 구간 전에 미리 만든다 — 폴더가 없는 채로 여러 스레드가 동시에 `create_directories` 를 부르지 않게 한다(어차피 매니페스트를 쓸 때 만들어질 폴더다).
             */
            static void cookTasks( const vector<FormatTask>& listTask, const CookState& state, vector<FormatResult>& outListResult )
            {
                outListResult.clear();
                outListResult.resize( listTask.size() );

                unordered_map<string, uint32> mapChainIndexByOutPath;
                vector<vector<uint32>>        listChain;
                unordered_set<string>         uniqueBinFolder;
                vector<AbsolutePath>          listBinFolder;
                for ( uint32 taskIndex = 0; taskIndex < static_cast<uint32>( listTask.size() ); ++taskIndex )
                {
                    const FormatTask& task = listTask[taskIndex];
                    if ( uniqueBinFolder.insert( task._outDir.str() ).second )
                        listBinFolder.push_back( task._outDir );
                    const string chainKey = StringUtil::toLower( task._outPath.c_str() );
                    const auto   chainIt  = mapChainIndexByOutPath.find( chainKey );
                    if ( chainIt == mapChainIndexByOutPath.end() )
                    {
                        mapChainIndexByOutPath.emplace( chainKey, static_cast<uint32>( listChain.size() ) );
                        listChain.push_back( vector<uint32>{ taskIndex } );
                    }
                    else
                    {
                        listChain[chainIt->second].push_back( taskIndex );
                    }
                }
                for ( const AbsolutePath& outDir : listBinFolder )
                {
                    // 못 만들면 ensure 가 폴더와 이유를 남기고, 그 폴더의 작업은 쓰기 실패로 결과(`outListResult`)에 남는다.
                    (void)FileUtil::ensureFolderExists( outDir );
                }

                // 사슬 하나에 컴파일 요청 하나다 — 사슬 안의 작업은 같은 요청(같은 소스 · 진입점 · define)의 중복이다.
                vector<ShaderCompileDesc> listDesc;
                listDesc.reserve( listChain.size() );
                for ( const vector<uint32>& listTaskIndex : listChain )
                {
                    const FormatTask&        task    = listTask[listTaskIndex.front()];
                    const ShaderCookRequest& request = *task._pRequest;
                    listDesc.push_back( request.makeCompileDesc( task._format, state._enginePolicy ) );
                }
                BatchReceiver        receiver{ &listTask, &listChain, &listDesc };
                vector<FormatResult> listChainResult =
                    ShaderCompiler::compileBatch( makeKey(), listDesc, ShaderRecordScope::Source, SW_DELEGATE_METHOD( ShaderCompileTransform<FormatResult>, &BatchReceiver::finishChain, &receiver ) );
                // 사슬의 첫 작업이 결과를 갖고, 같은 바이너리를 만드는 나머지 작업은 실패만 함께 센다(한 스레드 — 묶음 뒤).
                for ( size_t chainIndex = 0; chainIndex < listChain.size(); ++chainIndex )
                {
                    const vector<uint32>& listTaskIndex  = listChain[chainIndex];
                    const bool            bFailed        = listChainResult[chainIndex]._bCompileFailed;
                    outListResult[listTaskIndex.front()] = std::move( listChainResult[chainIndex] );
                    for ( const uint32 taskIndex : listTaskIndex )
                    {
                        outListResult[taskIndex]._bCompileFailed = bFailed;
                    }
                }
            }

            /**
             * @brief 작업 결과를 작업 순서(요청 순서 × 포맷 순서)대로 카운터와 매니페스트에 합칩니다. 병렬로 돌았어도 직렬 쿠킹과 같은 순서라 매니페스트의 내용과 카운터가 같습니다.
             */
            static void mergeResults( const vector<FormatTask>& listTask, vector<FormatResult>& inoutListResult, CookState& inoutState )
            {
                Duration reflect{};
                for ( uint32 taskIndex = 0; taskIndex < static_cast<uint32>( listTask.size() ); ++taskIndex )
                {
                    const FormatTask& task   = listTask[taskIndex];
                    FormatResult&     result = inoutListResult[taskIndex];
                    reflect += result._reflect;
                    if ( result._bCooked )
                        ++inoutState._summary._cookedCount;
                    if ( result._bCompileFailed )
                    {
                        ++inoutState._summary._failedCount;
                        SW_LOG_ERROR_ID( "ShaderCooker.ShaderCookFailed", "Shader cook failed: %# (%#) -> %#", task._normPath, task._pRequest->_entryPoint, task._outPath.str() );
                    }

                    // 새로 쿠킹했든 이미 최신이든 매니페스트에는 항상 넣는다. 같은 바이너리를 만드는 뒤 작업은 이미 든 항목을 건너뛴다.
                    ShaderReflectionLibrary::EntryMap& manifest = inoutState._mapManifest[task._outDir.str()];
                    if ( ContainerUtil::contains( manifest, task._fileName ) )
                        continue;
                    if ( result._pReflection != nullptr )
                    {
                        inoutState._summary._contractViolationCount += result._violationCount;
                        manifest.emplace( task._fileName, std::move( result._pReflection ) );
                    }
                    else if ( result._bUnreadable )
                    {
                        ++inoutState._summary._failedCount;
                        SW_LOG_ERROR_ID( "ShaderCooker.CookedShaderBinaryCould", "Cooked shader binary could not be read for the reflection manifest: %#", task._outPath.str() );
                    }
                }
                inoutState._summary._reflect = reflect;
            }

            /**
             * @brief 셰이더(소스 · 진입점 · 형식)마다 변형 수와 서로 다른 바이트코드 수를 세어, 겹친 변형이 가장 많은 것부터 남깁니다.
             * @details 바이트가 같은 변형은 컴파일은 한 번이지만 요청 · 전처리 · 바이너리 파일은 변형마다 든다 — 어느 셰이더의 define 이 그 단계에 쓰이지 않는지 이 표로 보고 요청에서 뺀다.
             */
            static void logVariantOverlap( const vector<FormatTask>& listTask, const vector<FormatResult>& listResult )
            {
                struct Overlap
                {
                    string                _label;
                    uint32                _variantCount{ 0 };
                    unordered_set<uint64> _uniqueHash;

                    size_t getRepeatCount() const { return _variantCount - _uniqueHash.size(); }
                };
                static constexpr size_t        kMaxLine = 20;
                unordered_map<string, Overlap> mapOverlap;
                unordered_set<uint64>          uniqueHash;
                uint32                         variantCount = 0;
                for ( size_t index = 0; index < listTask.size(); ++index )
                {
                    if ( listResult[index]._bytecodeHash == 0 )
                        continue;
                    StringBuilder<constant::buffer::kMax256> labelBuilder;
                    labelBuilder.appendFormat( "%# %# [%#]", listTask[index]._source.c_str(), listTask[index]._pRequest->_entryPoint, ShaderCooker::getSubfolderForFormat( listTask[index]._format ) );
                    Overlap& overlap = mapOverlap[labelBuilder.toString()];
                    ++overlap._variantCount;
                    overlap._uniqueHash.insert( listResult[index]._bytecodeHash );
                    uniqueHash.insert( listResult[index]._bytecodeHash );
                    ++variantCount;
                }
                vector<const Overlap*> listOverlap;
                for ( auto& [label, overlap] : mapOverlap )
                {
                    overlap._label = label;
                    if ( overlap.getRepeatCount() > 0 )
                        listOverlap.push_back( &overlap );
                }
                VectorUtil::sort( listOverlap, []( const Overlap* pLeft, const Overlap* pRight )
                { return pLeft->getRepeatCount() != pRight->getRepeatCount() ? pLeft->getRepeatCount() > pRight->getRepeatCount() : pLeft->_label < pRight->_label; } );
                SW_LOG_INFO_ID( "ShaderCooker.VariantOverlap", "Shader variants: %# binaries hold %# distinct bytecodes", variantCount, static_cast<uint32>( uniqueHash.size() ) );
                for ( size_t index = 0; index < listOverlap.size() && index < kMaxLine; ++index )
                {
                    SW_LOG_INFO_ID( "ShaderCooker.VariantOverlapShader", "Shader variants: %# - %# variants, %# distinct", listOverlap[index]->_label, listOverlap[index]->_variantCount,
                                    static_cast<uint32>( listOverlap[index]->_uniqueHash.size() ) );
                }
            }

            /** @brief 칸 형식(GL · WebGPU)의 @p reflection 이 읽는 엔진 텍스처 역할의 비트입니다. 결합 샘플러의 이름은 형식마다 달라 칸 번호로 본다. */
            static uint64 makeEngineTextureMask( const ShaderReflectionData& reflection )
            {
                uint64 mask = 0;
                for ( const ShaderReflectionData::ReflectedBinding& binding : reflection._listResource )
                {
                    if ( binding._type != ShaderBindingType::Texture && binding._type != ShaderBindingType::Sampler )
                        continue;
                    for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
                    {
                        if ( binding._bindPoint == RHITextureParameter( role ).getEmulatedRegister() )
                            mask |= EnumUtil::bit<uint64>( role );
                    }
                }
                return mask;
            }

            /**
             * @brief 웹 단계 텍스처 한도(16) 때문에 조명 픽셀 셰이더에서 빠진 엔진 텍스처를 셰이더마다 한 줄로 남깁니다(common.hlsli 의 단계 텍스처 예산).
             * @details 웹 리플렉션만으로는 예산이 뺀 읽기와 셰이더가 본디 하지 않는 읽기를 가르지 못한다. 같은 변형을 한도가 넉넉한 GL 로도 컴파일해 견준다.
             *          웹에서 읽는 역할이 같은 변형은 대표 하나만 컴파일한다. 기록은 요청마다 둔다(소스마다 두면 GL 쿠킹의 기록을 덮는다).
             *          shortcut: 대표가 묶음의 손실을 대신한다, 웹에서 읽는 역할은 같고 GL 에서 읽는 역할이 다른 변형이 생기면 묶음 열쇠에 define 을 더할지 정한다.
             */
            static void logWebTextureLoss( const vector<FormatTask>& listTask, const vector<FormatResult>& listResult, const ShaderEnginePolicy& enginePolicy )
            {
                struct VariantGroup
                {
                    const FormatTask* _pTask{ nullptr };
                    uint64            _webMask{ 0 };
                    uint32            _variantCount{ 0 };
                };
                vector<VariantGroup>          listGroup;
                vector<ShaderCompileDesc>     listDesc; // `listGroup` 과 짝
                unordered_map<string, size_t> mapGroupIndex;
                for ( size_t index = 0; index < listTask.size(); ++index )
                {
                    const FormatTask&        task      = listTask[index];
                    const ShaderCookRequest& request   = *task._pRequest;
                    const bool               bWebPixel = task._format == RHIBackend::WebGPU && request._stage == ShaderStage::Pixel;
                    if ( bWebPixel == false || listResult[index]._pReflection == nullptr )
                        continue;
                    const uint64 webMask = makeEngineTextureMask( *listResult[index]._pReflection );
                    if ( ( webMask & EnumUtil::bit<uint64>( EngineTextureRole::ShadowMap ) ) == 0 )
                        continue; // 조명하지 않는 셰이더는 예산이 고르는 읽기가 없다
                    StringBuilder<constant::buffer::kMax256> key;
                    key.appendFormat( "%# %# %#", task._source.c_str(), request._entryPoint, webMask );
                    const auto [iter, bInserted] = mapGroupIndex.emplace( key.toString(), listGroup.size() );
                    if ( bInserted )
                    {
                        listGroup.push_back( VariantGroup{ &task, webMask, 0 } );
                        listDesc.push_back( request.makeCompileDesc( RHIBackend::OpenGL, enginePolicy ) );
                    }
                    ++listGroup[iter->second]._variantCount;
                }
                if ( listGroup.empty() )
                    return;

                const vector<ShaderCompileResult> listFull = ShaderCompiler::compileBatch( makeKey(), listDesc, ShaderRecordScope::Request );
                for ( size_t index = 0; index < listGroup.size(); ++index )
                {
                    const VariantGroup&                  group     = listGroup[index];
                    const expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( listFull[index]._bytecode, RHIBackend::OpenGL );
                    if ( reflected.has_value() == false )
                    {
                        SW_LOG_WARNING_ID( "ShaderCooker.WebTextureLossUnknown", "웹에서 빠진 텍스처 읽기를 견주지 못했다: %# %# - OpenGL 판을 얻지 못했다: %# %#", group._pTask->_source.c_str(),
                                           group._pTask->_pRequest->_entryPoint, listFull[index]._errorMessage, reflected.error() );
                        continue;
                    }
                    const uint64   lostMask = makeEngineTextureMask( *reflected ) & ~group._webMask;
                    vector<string> listLost;
                    for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
                    {
                        // 가상 그림자는 웹 전체가 끄고 실행 중에 따로 알린다(`FrameRenderer.VirtualShadowUnsupported`)
                        if ( role != EngineTextureRole::VirtualShadowPool && ( lostMask & EnumUtil::bit<uint64>( role ) ) != 0 )
                            listLost.emplace_back( RenderPassInputSignature::getEngineTextureRoleName( role ) );
                    }
                    if ( listLost.empty() == false )
                    {
                        SW_LOG_INFO_ID( "ShaderCooker.WebTextureLoss", "웹 텍스처 한도로 빠진 읽기: %# %# 변형 %# 개 - %#", group._pTask->_source.c_str(), group._pTask->_pRequest->_entryPoint,
                                        group._variantCount, StringUtil::join( listLost, ", " ) );
                    }
                }
            }

            /**
             * @brief RHI 폴더별 리플렉션 매니페스트를 쓰고, 그 매니페스트에 없는 옛 파일을 지웁니다. 매니페스트를 못 쓴 폴더는 지우지 않습니다(다음 쿠킹이 다시 판정한다).
             * @details 옛 바이너리를 지우는 것은 쿠커의 일이다: 이 쿠킹은 요청을 모두 훑어 매니페스트를 새로 썼으므로 매니페스트 밖의 바이너리는 어떤 요청도 만들지 않는 것이다
             *          (퍼뮤테이션 해시가 바뀌었거나 셰이더 · 목록 줄이 사라진 것). 남겨 두면 `--verify-shaders` 가 지고 배포 팩에 실린다.
             */
            static void writeManifests( CookState& inoutState )
            {
                for ( const auto& [folderText, manifest] : inoutState._mapManifest )
                {
                    const AbsolutePath manifestFolder = FileUtil::toDiskPath( folderText ); // 맵 열쇠 글이다(`_outDir`)
                    if ( ShaderReflectionLibrary::save( manifest, manifestFolder ) == false )
                    {
                        SW_LOG_ERROR_ID( "ShaderCooker.ShaderReflectionManifestCould", "Shader reflection manifest could not be written: %#", folderText );
                        ++inoutState._summary._failedCount;
                        continue;
                    }
                    if ( removeUnlistedFiles( manifestFolder, manifest, inoutState._summary._removedCount ) == false )
                        ++inoutState._summary._failedCount;
                }
                engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().getReflectionManifests().clear();
            }

            /**
             * @brief 출처가 하나도 닿지 않은 요청을 @p inoutListRequest 에서 빼고 뺀 수를 로그로 남깁니다(`ShaderCookRequest::isAnyOriginReached`).
             * @details 팩이 그 변형을 싣지 않으므로(`PackCooker::isStrippedShaderVariant`) 굽지 않는다. 유니티 variant stripping · 언리얼 쿠커가 쿠킹하는 머티리얼의 셰이더 맵만 컴파일하는 자리다.
             */
            static void removeUnreachedRequests( const unordered_set<string>& uniqueReachedAsset, vector<ShaderCookRequest>& inoutListRequest )
            {
                const size_t requestCount   = inoutListRequest.size();
                const size_t unreachedCount = VectorUtil::removeIf( inoutListRequest, [&uniqueReachedAsset]( const ShaderCookRequest& request )
                { return ShaderCookRequest::isAnyOriginReached( request._listOrigin, uniqueReachedAsset ) == false; } );
                if ( unreachedCount > 0 )
                    SW_LOG_INFO_ID( "ShaderCooker.UnreachedVariantsNotCooked", "Shader cook: %# of %# requests come only from pipelines and materials the packs do not reach - not cooked", unreachedCount, requestCount );
            }

            /**
             * @brief 콘텐츠 루트 @p contentRoot(비면 찾아 둔 루트)가 굽는 요청을 @p outListRequest 에 모읍니다. 생성 셰이더 소스(머티리얼 그래프)를 먼저 맞춘다.
             * @return 루트가 없거나, 생성물을 맞추지 못했거나, 요청을 못 모았거나 하나도 없으면 오류를 남기고 false 입니다. 부르는 쪽은 쿠킹 실패로 센다.
             */
            [[nodiscard]] static bool collectRequests( const AbsolutePath& contentRoot, vector<ShaderCookRequest>& outListRequest )
            {
                // 루트를 주지 않으면 찾아 둔 콘텐츠 루트다. 그것도 없으면 쿠킹하지 못한다(작업 폴더 기준 "Resource" 로 짐작하지 않는다).
                const AbsolutePath rootDir = contentRoot.empty() ? engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath() : contentRoot;
                if ( rootDir.empty() || FileUtil::isFolder( rootDir ) == false )
                {
                    SW_LOG_ERROR_ID( "ShaderCooker.ContentRootDirectoryDoes", "Content root directory does not exist: '%#'", rootDir.c_str() );
                    return false;
                }

                SW_LOG_INFO_ID( "ShaderCooker.StartingBatchShaderCook", "Starting batch shader cook across all domains in '%#'...", rootDir.c_str() );

                // 생성된 셰이더 소스(머티리얼 그래프)를 먼저 맞춘다 — 그 뒤로는 손으로 쓴 셰이더 · 머티리얼과 같은 입력이다(컴파일 기록이 내용 해시로 추적한다).
                // 쿠커와 컴파일러가 모두 DevTools 라 직접 부른다(생성기가 하나뿐이다 — 언리얼 쿠커도 머티리얼 번역기를 직접 부른다).
                uint32 generatedCount = 0;
                if ( MaterialGraphCooker::cookAll( engine::EngineScopeUtil::getSubsystem<AssetPaths>(), rootDir, WriteMode::Apply, &generatedCount ) == false )
                    return false; // 낡은 생성물을 쿠킹하지 않는다

                // 렌더 파이프라인 에셋과 엔진 데이터로 요청을 한꺼번에 모은다
                if ( ShaderCookRequestCollector::collectAllRequests( rootDir, outListRequest ) == false )
                {
                    SW_LOG_ERROR_ID( "ShaderCooker.ShaderCookRequestsCould", "Shader cook requests could not be collected - engine default assets are missing or incomplete" );
                    return false;
                }
                if ( outListRequest.empty() )
                {
                    SW_LOG_ERROR_ID( "ShaderCooker.ShaderCookNoRequests", "Shader cook has no requests under '%#' - nothing would be cooked", rootDir.c_str() );
                    return false; // 아무것도 쿠킹하지 않은 채 성공으로 끝나지 않는다
                }
                return true;
            }

            /**
             * @brief 요청 @p listRequest 가 굽는 도메인마다 스테이징 @p cookedDir 의 @p listTargetFormat 바이너리가 소스와 맞는지 판정해 문제를 @p outListProblem 에 적습니다(`ShaderBatchCooker::validateCookedShaders` 의 본체).
             * @details 요청은 굽기에 준 것과 같은 목록이어야 한다. 굽지 않은 변형을 빠진 것으로 잡지 않게.
             */
            static void validateCookRequests( const AbsolutePath& cookedDir, const vector<ShaderCookRequest>& listRequest, const vector<RHIBackend>& listTargetFormat, vector<string>& outListProblem )
            {
                const AssetPaths&                    assetPaths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
                const optional<ShaderSourceResolver> resolver   = ShaderSourceResolver::make( assetPaths );
                if ( resolver.has_value() == false )
                {
                    outListProblem.emplace_back( "the shader include roots cannot be resolved (see the error above)" );
                    return;
                }
                vector<string> listDomain;
                ShaderBatchCooker::collectCookedDomains( listRequest, listDomain );
                // 가려진 헤더는 소스의 일이라 포맷과 무관하다 — 도메인마다 한 번 문제로 적는다.
                for ( const string& domain : listDomain )
                {
                    const optional<DiskPath> shadersFolder = assetPaths.toDiskPath( PathUtil::joinPath( domain, constant::path::kShaderFolder ) );
                    if ( shadersFolder.has_value() && FileUtil::isFolder( *shadersFolder ) )
                        (void)resolver->getIncludeResolver().validateNoShadowedHeaders( *shadersFolder, outListProblem );
                }
                const ShaderEnginePolicy enginePolicy = ShaderEnginePolicy::capture();
                for ( const RHIBackend targetFormat : listTargetFormat )
                {
                    // 폴더마다 그 폴더의 바이너리를 만드는 요청 — 굽는 것(`planRequest`)과 같은 자리 규칙이다.
                    unordered_map<string, unordered_map<string, const ShaderCookRequest*>> mapFolder;
                    for ( const ShaderCookRequest& request : listRequest )
                    {
                        optional<BinarySlot> slot = findBinarySlot( request, targetFormat );
                        if ( slot.has_value() )
                            mapFolder[slot->_binFolder].emplace( std::move( slot->_fileName ), &request );
                    }
                    // 요청마다 지금 맞는 바이트코드 해시 — 소스마다의 기록을 한 번씩만 연다.
                    vector<const ShaderCookRequest*> listPlanned;
                    vector<ShaderCompileDesc>        listDesc;
                    for ( const auto& [binFolder, mapRequest] : mapFolder )
                    {
                        for ( const auto& [fileName, pRequest] : mapRequest )
                        {
                            listPlanned.push_back( pRequest );
                            listDesc.push_back( pRequest->makeCompileDesc( targetFormat, enginePolicy ) );
                        }
                    }
                    const vector<optional<uint64>>                  listHash = ShaderCompiler::findCurrentBytecodeHashes( listDesc );
                    unordered_map<const ShaderCookRequest*, uint64> mapBytecodeHash;
                    for ( size_t index = 0; index < listPlanned.size(); ++index )
                    {
                        if ( listHash[index].has_value() )
                            mapBytecodeHash.emplace( listPlanned[index], *listHash[index] );
                    }
                    for ( const string& domain : listDomain )
                    {
                        const string binFolder = ShaderBinaryLocation::makeForDomain( domain, targetFormat )._binFolder;
                        validateBinaryFolder( cookedDir.join( binFolder ), binFolder, mapFolder[binFolder], mapBytecodeHash, outListProblem );
                    }
                }
            }

            /** @brief 요청 @p listRequest 가 @p targetFormat 으로 만드는 바이너리의 스테이징 기준 id 와 그 원본 · 출처 묶음을 @p outMapBinaryOrigin 에 모읍니다(`ShaderBatchCooker::cookShadersForPack`). */
            static void collectRequestedBinaries( const vector<ShaderCookRequest>& listRequest, RHIBackend targetFormat, PackShaderBinaryMap& outMapBinaryOrigin )
            {
                outMapBinaryOrigin.clear();
                for ( const ShaderCookRequest& request : listRequest )
                {
                    const optional<BinarySlot> slot = findBinarySlot( request, targetFormat );
                    if ( slot.has_value() == false )
                        continue;
                    // 바이너리 이름에 경로 · 진입점 · 스테이지 · 퍼뮤테이션이 다 들어 요청 하나가 바이너리 하나다. 그래도 출처는 합쳐 둔다(같은 이름이면 같은 바이너리).
                    // 묶음은 요청과 같이 든다. 글 목록을 복사하면 바이너리 × 묶음마다 할당이 쌓인다.
                    PackShaderBinary& binary = outMapBinaryOrigin[PathUtil::normalizePath( PathUtil::joinPath( slot->_binFolder, slot->_fileName ) ).str()];
                    binary._sourceID         = PathUtil::normalizePath( request._shaderPath ).str();
                    binary._listOrigin.insert( binary._listOrigin.end(), request._listOrigin.begin(), request._listOrigin.end() );
                }
            }

            /** @brief 굽기 결과에서 졌는지만 남깁니다(워커에서 불린다 — `ShaderBatchCooker::bakeDevelopmentShaders`). */
            static uint8 isBakeFailed( uint32 /*requestIndex*/, const ShaderCompileResult& result ) { return result._bSuccess ? SW_FALSE : SW_TRUE; }

            /**
             * @brief @p desc 의 형식에서 장치 능력으로 define 이 느는 변형입니다(11_1 이상 DX11 장치의 메시지 링 자리). 늘지 않으면 없음입니다.
             * @details 그 define 은 굽는 때 모른다 — 런타임과 같은 함수(`RHIShaderRequest::applyDeviceDefines`)로 능력이 있는 장치의 변형을 만든다. 개발 굽기(`collectBakeVariants`)와
             *          컴파일 계획(`writeCompilePlan`)이 이 규칙 하나를 쓴다. define 이 늘 때만이다 — 줄어든 결과(쓰지 못하는 장치의 앞 단계)는 다른 요청의 기본 변형과 같은 키라
             *          `compileBatch` 에 같은 변형을 둘 넣게 된다.
             */
            static optional<ShaderCompileDesc> makeDeviceVariant( const ShaderCompileDesc& desc )
            {
                ShaderCompileDesc deviceDesc = desc;
                RHIShaderRequest::applyDeviceDefines( deviceDesc, RHIAvailability::getStaticCapabilities( desc._targetFormat ) );
                if ( deviceDesc._listDefine.size() > desc._listDefine.size() )
                    return deviceDesc;
                return nullopt;
            }

            /** @brief 컴파일 계획의 요청 한 줄입니다(`ShaderBatchCooker::writeCompilePlan`). @p formats 은 그 변형을 굽는 형식이다. */
            static void writePlanRequest( JSONWriter& writer, const ShaderCompileDesc& desc, const vector<RHIBackend>& listFormat )
            {
                writer.beginObject();
                writer.key( ShaderPlanKey::kSource );
                writer.valueString( desc._source.str() );
                writer.key( ShaderPlanKey::kEntry );
                writer.valueString( desc._entryPoint );
                writer.key( ShaderPlanKey::kStage );
                writer.valueString( ShaderStageInfo::find( desc._stage )._pTag );
                writer.key( ShaderPlanKey::kDefines );
                writeDefineArray( writer, desc._listDefine );
                writer.key( ShaderPlanKey::kFormats );
                writer.beginArray();
                for ( const RHIBackend format : listFormat )
                {
                    writer.valueString( ShaderCooker::getSubfolderForFormat( format ) );
                }
                writer.endArray();
                writer.endObject();
            }

            /** @brief 요청들을 셰이더 DDC 에만 굽습니다(`ShaderBatchCooker::bakeDevelopmentShaders` 의 본체). */
            [[nodiscard]] static bool bakeRequests( const vector<ShaderCookRequest>& listRequest )
            {
                const Stopwatch              watch;
                const span<const RHIBackend> listBackend = RHIAvailability::getScenarioBackends();
                vector<ShaderCompileDesc>    listDesc;
                ShaderBatchCooker::collectBakeVariants( listRequest, vector<RHIBackend>( listBackend.begin(), listBackend.end() ), listDesc );
                const vector<uint8> listFailed  = ShaderCompiler::compileBatch( makeKey(), listDesc, ShaderRecordScope::Request, SW_DELEGATE_FUNCTION( ShaderCompileTransform<uint8>, &isBakeFailed ) );
                uint32              failedCount = 0;
                for ( size_t index = 0; index < listDesc.size(); ++index )
                {
                    if ( listFailed[index] == SW_FALSE )
                        continue;
                    ++failedCount;
                    SW_LOG_ERROR_ID( "ShaderCooker.DevelopmentShaderFailed", "Shader does not compile: '%#' %# (%#)", listDesc[index]._source.str(), listDesc[index]._entryPoint,
                                     ShaderCooker::getSubfolderForFormat( listDesc[index]._targetFormat ) );
                }
                SW_LOG_INFO_ID( "ShaderCooker.DevelopmentShadersBaked", "Development shaders baked for every scenario backend: %# request(s) from %# variant(s), %# failed, %# ms", listDesc.size(), listRequest.size(), failedCount,
                                watch.getElapsed().toMilliseconds() );
                return failedCount == 0;
            }
        };

        /** @brief 쿠킹을 시작하지 못한 요약입니다(실패 하나로 센다 — `App --cook-shaders` 가 실패로 끝난다). */
        ShaderCookSummary makeFailed()
        {
            ShaderCookSummary summary{};
            summary._failedCount = 1;
            return summary;
        }

        /** @brief `shaders` 폴더 칸 앞의 도메인입니다(`game/Shaders/x.hlsl` → `game`). 빈 값 규칙은 `getShadersFolder` 와 같습니다. */
        optional<string_view> getDomain( const ShaderSourceID& self )
        {
            const optional<string_view> shadersFolder = self.getShadersFolder();
            if ( shadersFolder.has_value() == false )
                return nullopt;
            // 끝 칸은 `shaders` 와 길이가 같다(대소문자만 다를 수 있다) - 그 칸과 앞 `/` 를 뗀다.
            return shadersFolder->substr( 0, shadersFolder->size() - string_view( constant::path::kShaderFolder ).size() - 1 );
        }
    } // namespace

    void ShaderBatchCooker::collectBakeVariants( const vector<ShaderCookRequest>& listRequest, const vector<RHIBackend>& listBackend, vector<ShaderCompileDesc>& outListDesc )
    {
        const ShaderEnginePolicy enginePolicy = ShaderEnginePolicy::capture();
        outListDesc.clear();
        for ( const ShaderCookRequest& request : listRequest )
        {
            for ( const RHIBackend backend : listBackend )
            {
                if ( ShaderBatchCookerInternal::findBinarySlot( request, backend ).has_value() == false )
                    continue;
                ShaderCompileDesc desc = request.makeCompileDesc( backend, enginePolicy );
                // 능력이 없는 장치가 청하는 원래 요청도 남긴다.
                optional<ShaderCompileDesc> deviceDesc = ShaderBatchCookerInternal::makeDeviceVariant( desc );
                outListDesc.push_back( std::move( desc ) );
                if ( deviceDesc.has_value() )
                    outListDesc.push_back( std::move( *deviceDesc ) );
            }
        }
    }

    bool ShaderBatchCooker::bakeDevelopmentShaders()
    {
        vector<ShaderCookRequest> listRequest;
        if ( ShaderCookRequestCollector::collectAllRequests( engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath(), listRequest, ShaderRequestUse::Development ) == false )
        {
            SW_LOG_ERROR_ID( "ShaderCooker.DevelopmentRequestsUnavailable", "The development shader requests could not be collected (see the error above)" );
            return false;
        }
        return ShaderBatchCookerInternal::bakeRequests( listRequest );
    }

    ShaderCookSummary ShaderBatchCooker::cookAllShaders( const AbsolutePath&       cookedDir,
                                                         const AbsolutePath&       contentRoot,
                                                         const vector<RHIBackend>& listTargetFormat,
                                                         ShaderCookScope           scope )
    {
        // 표본은 빈 스테이징에만 굽는다 — 쿠커가 요청 밖의 바이너리를 지우므로 채워진 스테이징을 표본으로 덮으면 쿠킹본을 잃는다.
        vector<ShaderCookSampleAxis> listSampleAxis;
        if ( scope == ShaderCookScope::Sample )
        {
            vector<AbsolutePath> listExisting;
            // 폴더가 없으면 빈 스테이징이다. 있는데 다 훑지 못했으면 빈 것으로 보지 않는다(남은 쿠킹본을 표본이 지운다).
            const bool                           bListed              = FileUtil::isFolder( cookedDir ) == false || FileUtil::collectFiles( cookedDir, "", listExisting, ScanDepth::Recursive );
            const expected<ShaderCookSampleRule> rule                 = ConfigReader::readConfig( ShaderCookSampleRule::kConfigFile );
            const bool                           bFreshFolderWithRule = cookedDir.empty() == false && bListed && listExisting.empty() && rule.has_value();
            if ( bFreshFolderWithRule == false )
            {
                if ( rule.has_value() == false )
                    SW_LOG_ERROR_ID( "ShaderCooker.SampleRuleInvalid", "%#", rule.error() );
                else
                    SW_LOG_ERROR_ID( "ShaderCooker.SampleNeedsEmptyStaging", "A sample cook needs an empty cooked folder (it would remove the binaries it does not cook): '%#'", cookedDir.str() );
                return makeFailed();
            }
            listSampleAxis = rule->_listCoverAxis;
        }

        vector<ShaderCookRequest> listRequest;
        if ( ShaderBatchCookerInternal::collectRequests( contentRoot, listRequest ) == false )
            return makeFailed();
        if ( scope == ShaderCookScope::Sample )
        {
            const size_t requestCount = listRequest.size();
            listRequest               = selectSample( listRequest, listSampleAxis );
            SW_LOG_INFO_ID( "ShaderCooker.SampleSelected", "Sample cook: %# of %# requests cover every value of the rule axes (%#)", listRequest.size(), requestCount, ShaderCookSampleRule::kConfigFile.getPath() );
        }
        return cookRequests( cookedDir, listRequest, listTargetFormat );
    }

    bool ShaderBatchCooker::cookShadersForPack( const AbsolutePath& cookedDir, RHIBackend targetFormat, const unordered_set<string>& uniqueReachedAsset,
                                                PackShaderBinaryMap& outMapBinaryOrigin, vector<string>& outListProblem )
    {
        using Internal = ShaderBatchCookerInternal;
        vector<ShaderCookRequest> listRequest;
        if ( Internal::collectRequests( {}, listRequest ) == false )
            return false;
        // 바이너리 표는 닿지 않은 요청까지 담는다. 팩 쿠커가 이 표로 싣지 않을 변형을 가른다(`PackCooker::isStrippedShaderVariant`).
        Internal::collectRequestedBinaries( listRequest, targetFormat, outMapBinaryOrigin );
        Internal::removeUnreachedRequests( uniqueReachedAsset, listRequest );
        const vector<RHIBackend> listTargetFormat{ targetFormat };
        if ( cookRequests( cookedDir, listRequest, listTargetFormat ).isClean() == false )
            return false;
        Internal::validateCookRequests( cookedDir, listRequest, listTargetFormat, outListProblem );
        return outListProblem.empty();
    }

    void ShaderCookSampleRule::validate( ValidationContext& context ) const
    {
        if ( _listCoverAxis.empty() )
        {
            context.addError( "ShaderCookSampleRule.Invalid", "_listCoverAxis needs at least one axis" );
            return;
        }
        for ( size_t index = 1; index < _listCoverAxis.size(); ++index )
        {
            if ( std::find( _listCoverAxis.begin(), _listCoverAxis.begin() + static_cast<ptrdiff_t>( index ), _listCoverAxis[index] ) != _listCoverAxis.begin() + static_cast<ptrdiff_t>( index ) )
            {
                context.addError( "ShaderCookSampleRule.Invalid", "_listCoverAxis takes each axis once" );
                return;
            }
        }
    }

    vector<ShaderCookRequest> ShaderBatchCooker::selectSample( const vector<ShaderCookRequest>& listRequest, const vector<ShaderCookSampleAxis>& listAxis )
    {
        // 축마다 이미 덮은 값. 값 글은 축 안에서만 견주므로 축끼리 섞이지 않는다.
        vector<unordered_set<string>> listCovered( listAxis.size() );
        vector<ShaderCookRequest>     listSample;
        vector<string>                listValue;
        for ( const ShaderCookRequest& request : listRequest )
        {
            bool bAddsValue = false;
            for ( size_t axisIndex = 0; axisIndex < listAxis.size(); ++axisIndex )
            {
                listValue.clear();
                switch ( listAxis[axisIndex] )
                {
                    case ShaderCookSampleAxis::Source:
                    {
                        listValue.push_back( request._shaderPath );
                        break;
                    }
                    case ShaderCookSampleAxis::EntryPoint:
                    {
                        StringBuilder<>::emplaceFormatTo( listValue, "%#|%#", request._shaderPath, request._entryPoint );
                        break;
                    }
                    case ShaderCookSampleAxis::Stage:
                    {
                        listValue.push_back( to_string( static_cast<uint32>( request._stage ) ) );
                        break;
                    }
                    case ShaderCookSampleAxis::PermutationDefine:
                    {
                        if ( request._listPermutation.empty() )
                            listValue.emplace_back(); // 퍼뮤테이션이 없는 갈래도 한 번 덮는다
                        listValue.insert( listValue.end(), request._listPermutation.begin(), request._listPermutation.end() );
                        break;
                    }
                }
                for ( const string& value : listValue )
                {
                    bAddsValue = listCovered[axisIndex].insert( value ).second || bAddsValue;
                }
            }
            if ( bAddsValue )
                listSample.push_back( request );
        }
        return listSample;
    }

    void ShaderBatchCooker::collectCookedDomains( const vector<ShaderCookRequest>& listRequest, vector<string>& outListDomain )
    {
        outListDomain.clear();
        unordered_set<string> uniqueDomain; // 목록은 처음 나온 순서를 지키고, 있는지는 집합으로 본다(요청 수 × 도메인 수를 훑지 않는다)
        for ( const ShaderCookRequest& request : listRequest )
        {
            const ShaderSourceID        source{ request._shaderPath }; // 도메인 값은 이 객체의 글을 가리킨다
            const optional<string_view> sourceDomain = getDomain( source );
            if ( sourceDomain.has_value() == false )
                continue;
            string domain{ *sourceDomain };
            if ( uniqueDomain.insert( domain ).second )
                outListDomain.push_back( std::move( domain ) );
        }
    }

    void ShaderBatchCooker::validateCookedShaders( const AbsolutePath& cookedDir, const vector<RHIBackend>& listTargetFormat, vector<string>& outListProblem )
    {
        vector<ShaderCookRequest> listRequest;
        if ( ShaderCookRequestCollector::collectAllRequests( engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath(), listRequest ) == false )
        {
            outListProblem.emplace_back( "shader cook requests could not be collected - cannot tell which domains are cooked" );
            return;
        }
        ShaderBatchCookerInternal::validateCookRequests( cookedDir, listRequest, listTargetFormat, outListProblem );
    }

    bool ShaderBatchCooker::writeCompilePlan( const AbsolutePath& planFile )
    {
        const AssetPaths&                    assetPaths  = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
        const AbsolutePath&                  contentRoot = assetPaths.getRootFolderPath();
        const optional<ShaderSourceResolver> resolver    = ShaderSourceResolver::make( assetPaths );
        vector<ShaderCookRequest>            listRequest;
        // 개발 요청은 배포 요청을 품고 보기 모드 · 메시지 변형을 더 든다 — 문법 검사(`shader-syntax-check`)가 그 define 도 한 번씩 컴파일한다.
        if ( resolver.has_value() == false || ShaderCookRequestCollector::collectAllRequests( contentRoot, listRequest, ShaderRequestUse::Development ) == false )
        {
            SW_LOG_ERROR_ID( "ShaderCooker.CompilePlanUnavailable", "The shader compile plan cannot be made: the include roots or the cook requests could not be resolved (see the error above)" );
            return false;
        }
        const ShaderEnginePolicy enginePolicy = ShaderEnginePolicy::capture();
        string                   text;
        JSONWriter               writer{ text, 1 };
        writer.beginObject();
        writer.key( "contentRoot" );
        writer.valueString( contentRoot.str() );
        // include 검색 순서의 루트 도메인(소스 폴더 다음) — 콘텐츠 루트 기준 상대 경로라 워크트리의 같은 자리로 옮겨 읽는다.
        writer.key( ShaderPlanKey::kIncludeRoots );
        writer.beginArray();
        for ( const ShaderIncludeResolver::RootDomain& rootDomain : resolver->getIncludeResolver().getRootDomains() )
        {
            string relative;
            if ( PathUtil::tryMakePathUnderRoot( contentRoot.str(), rootDomain._shadersFolder.str(), relative ) == false )
            {
                SW_LOG_ERROR_ID( "ShaderCooker.CompilePlanIncludeOutside", "The shader include root '%#' is not under the content root '%#'", rootDomain._shadersFolder.str(), contentRoot.str() );
                return false;
            }
            writer.valueString( PathUtil::normalizePath( relative ).str() );
        }
        writer.endArray();
        vector<ShaderMacroDefine> listEngineDefine;
        ShaderCompiler::appendEngineDefines( listEngineDefine, enginePolicy );
        writer.key( ShaderPlanKey::kEngineDefines );
        ShaderBatchCookerInternal::writeDefineArray( writer, listEngineDefine );
        writer.key( ShaderPlanKey::kStages );
        writer.beginObject();
        for ( const ShaderStage stage : EnumRange<ShaderStage>{} )
        {
            const ShaderStageInfo& info = ShaderStageInfo::find( stage );
            writer.key( info._pTag );
            writer.beginObject();
            writer.key( ShaderPlanKey::kMacro );
            writer.valueString( info._pStageMacro );
            writer.key( ShaderPlanKey::kEntry );
            writer.valueString( info._pEntryPoint );
            writer.endObject();
        }
        writer.endObject();
        // 형식 폴더 이름(`ShaderCooker::getSubfolderForFormat`)마다 스테이지별 명령줄 인자와 형식 define(`ShaderCompiler::appendTargetDefines`, 컴파일과 같은 함수). 이 플랫폼에서 낼 수 없는 형식은 뺀다.
        vector<RHIBackend> listFormat;
        for ( const RHIBackend format : EnumRange<RHIBackend>{} )
        {
            if ( ShaderBackendParams::makeCommandLineArguments( ShaderStage::Vertex, format ).empty() == false )
                listFormat.push_back( format );
        }
        writer.key( ShaderPlanKey::kFormats );
        writer.beginObject();
        for ( const RHIBackend format : listFormat )
        {
            writer.key( ShaderCooker::getSubfolderForFormat( format ) );
            writer.beginObject();
            for ( const ShaderStage stage : EnumRange<ShaderStage>{} )
            {
                writer.key( ShaderStageInfo::find( stage )._pTag );
                writer.beginArray();
                for ( const string& argument : ShaderBackendParams::makeCommandLineArguments( stage, format ) )
                {
                    writer.valueString( argument );
                }
                writer.endArray();
            }
            writer.endObject();
        }
        writer.endObject();
        writer.key( ShaderPlanKey::kFormatDefines );
        writer.beginObject();
        for ( const RHIBackend format : listFormat )
        {
            vector<ShaderMacroDefine> listTargetDefine;
            ShaderCompiler::appendTargetDefines( listTargetDefine, format );
            writer.key( ShaderCooker::getSubfolderForFormat( format ) );
            ShaderBatchCookerInternal::writeDefineArray( writer, listTargetDefine );
        }
        writer.endObject();
        writer.key( ShaderPlanKey::kWgslFormat );
        writer.valueString( ShaderCooker::getSubfolderForFormat( RHIBackend::WebGPU ) );
        // 헤더 단독 검사(shader-syntax-check --headers)가 빈 진입점을 컴파일하는 스테이지
        writer.key( ShaderPlanKey::kPixelStage );
        writer.valueString( ShaderStageInfo::find( ShaderStage::Pixel )._pTag );
        writer.key( ShaderPlanKey::kTint );
        writer.beginArray();
        for ( const string& argument : ShaderBackendParams::makeTintArguments() )
        {
            writer.valueString( argument );
        }
        writer.endArray();
        // define 은 쿠커가 컴파일에 넣는 것 그대로다(`ShaderCookRequest::makeCompileDesc`, 엔진 define · 스테이지 매크로 · 형식 define 은 위 칸).
        // 요청의 `formats` 는 쿠커가 그 요청을 굽는 형식 폴더다(`findBinarySlot`). shader-syntax-check 는 거기 없는 형식으로 컴파일하지 않는다.
        // 장치 능력으로 define 이 느는 형식은 그 변형을 그 형식만의 요청으로 한 줄 더 적는다(`makeDeviceVariant` — 개발 굽기와 같은 규칙). 문법 검사가 그 define 도 컴파일한다.
        writer.key( ShaderPlanKey::kRequests );
        writer.beginArray();
        vector<RHIBackend> listBaked;
        for ( const ShaderCookRequest& request : listRequest )
        {
            ShaderCompileDesc desc = request.makeCompileDesc( RHIBackend::DirectX12, enginePolicy );
            listBaked.clear();
            for ( const RHIBackend format : listFormat )
            {
                if ( ShaderBatchCookerInternal::findBinarySlot( request, format ).has_value() )
                    listBaked.push_back( format );
            }
            ShaderBatchCookerInternal::writePlanRequest( writer, desc, listBaked );
            for ( const RHIBackend format : listBaked )
            {
                desc._targetFormat                           = format; // define 은 형식과 무관하다(형식 define 은 위 칸) — 형식만 바꿔 그 형식의 장치 변형을 묻는다
                const optional<ShaderCompileDesc> deviceDesc = ShaderBatchCookerInternal::makeDeviceVariant( desc );
                if ( deviceDesc.has_value() )
                    ShaderBatchCookerInternal::writePlanRequest( writer, *deviceDesc, vector<RHIBackend>{ format } );
            }
        }
        writer.endArray();
        writer.endObject();
        if ( writer.isComplete() == false || FileUtil::writeFile( planFile, text ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderCooker.CompilePlanWriteFailed", "The shader compile plan could not be written to '%#'", planFile.str() );
            return false;
        }
        SW_LOG_INFO_ID( "ShaderCooker.CompilePlanWritten", "Shader compile plan: %# request(s) -> '%#'", static_cast<uint32>( listRequest.size() ), planFile.str() );
        return true;
    }

    ShaderCookSummary ShaderBatchCooker::cookRequests( const AbsolutePath&              cookedDir,
                                                       const vector<ShaderCookRequest>& listRequest,
                                                       const vector<RHIBackend>&        listTargetFormat )
    {
        using Internal = ShaderBatchCookerInternal;
        const Stopwatch     totalWatch;
        Internal::CookState state{ ShaderEnginePolicy::capture() }; // 쿠킹을 부른 스레드에서 뜬다 — 병렬 구간은 설정을 직접 읽지 않는다
        if ( cookedDir.empty() )
        {
            SW_LOG_ERROR_ID( "ShaderCooker.ShaderCookNeedsCooked", "Shader cook needs -cooked-dir=<folder> (the staging folder of cooked shaders, scenes and prefabs)" );
            return makeFailed();
        }
        state._resolver = ShaderSourceResolver::make( engine::EngineScopeUtil::getSubsystem<AssetPaths>() );
        if ( state._resolver.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderCooker.ShaderCookCannotResolve", "Shader cook cannot resolve the shader include roots (see the error above)" );
            return makeFailed();
        }
        state._cookedDir = cookedDir;

        // 같은 바이너리 이름에 다른 define 이 오면 한 파일을 두 변형이 덮어 틀린 셰이더가 조용히 실린다 — 쿠킹 실패로 세고 뒤 요청은 굽지 않는다.
        vector<uint8> listRejected( listRequest.size(), SW_FALSE );
        for ( const ShaderCookRequest::BinaryNameCollision& collision : ShaderCookRequest::findBinaryNameCollisions( listRequest ) )
        {
            ++state._summary._failedCount;
            listRejected[collision._secondIndex] = SW_TRUE;
            SW_LOG_ERROR_ID( "ShaderCooker.BinaryNameCollision", "Shader binary name %# of %# is claimed by two different define sets (request %# and %#) - the permutation hashes collide; rename a define",
                             collision._fileName, listRequest[collision._secondIndex]._shaderPath, static_cast<uint64>( collision._firstIndex ), static_cast<uint64>( collision._secondIndex ) );
        }
        vector<Internal::FormatTask> listTask;
        for ( size_t index = 0; index < listRequest.size(); ++index )
        {
            if ( listRejected[index] == SW_FALSE )
                Internal::planRequest( listRequest[index], listTargetFormat, state, listTask );
        }
        // 굽기 전에 할 일의 수를 알린다 — 빈 캐시에서는 한 시간 남짓 걸리는데 전체를 모르면 얼마나 남았는지 알 수 없었다(줄마다의 `CookedShader` 와 견준다).
        SW_LOG_INFO_ID( "ShaderCooker.PlannedTasks", "Planned %# shader cook tasks from %# requests across %# format(s)", static_cast<uint32>( listTask.size() ), static_cast<uint32>( listRequest.size() ),
                        static_cast<uint32>( listTargetFormat.size() ) );
        vector<Internal::FormatResult> listResult;
        const Stopwatch                batchWatch;
        Internal::cookTasks( listTask, state, listResult );
        state._summary._compile = batchWatch.getElapsed();
        Internal::logVariantOverlap( listTask, listResult );
        Internal::logWebTextureLoss( listTask, listResult, state._enginePolicy );
        Internal::mergeResults( listTask, listResult, state );
        Internal::writeManifests( state );
        state._summary._total = totalWatch.getElapsed();

        const ShaderCookSummary& summary = state._summary;
        if ( summary._contractViolationCount > 0 )
            SW_LOG_ERROR_ID( "ShaderCooker.BindingContractViolationsSee", "%# binding contract violations - see the [Binding contract] logs above and fix the shader declarations or binding_slots.hlsli.", summary._contractViolationCount );
        if ( summary._failedCount > 0 )
            SW_LOG_ERROR_ID( "ShaderCooker.ShaderCookingFailedItem", "Shader cooking failed for %# item(s) - they have no compile record, so the next cook retries them.", summary._failedCount );
        SW_LOG_INFO_ID( "ShaderCooker.ShaderCookingCompletedBinaries", "Shader cooking completed: %# binaries generated/updated, %# stale binaries removed (compile batch %# ms, of it reflection %# ms summed over workers, total %# ms).",
                        summary._cookedCount, summary._removedCount, summary._compile.toMilliseconds(), summary._reflect.toMilliseconds(), summary._total.toMilliseconds() );
        return summary;
    }
} // namespace sw
