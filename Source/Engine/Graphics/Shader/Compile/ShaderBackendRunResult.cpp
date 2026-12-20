#include "pch.h"

#include "Engine/Graphics/Shader/Compile/ShaderBackendRunResult.h"

#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Content/ContentHash.h"
#include "Engine/Graphics/RHI/RHIConstants.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Shader/Compile/SPIRVOpenGLPatch.h"
#include "Engine/Graphics/Shader/Compile/WebGPUShaderContainer.h"

#if defined( SW_HAS_DXC_API )
    #include <dxcapi.h>
#endif
#if defined( SW_PLATFORM_WINDOWS ) && !defined( SW_HAS_DXC_API )
    // SW_HAS_DXC_API 는 EnginePlatformHeaders.h 가 정한다 — 빠지면 DXC 경로가 조용히 꺼지고 테스트는 "컴파일러 없음" 으로 건너뛴다.
    #error "SW_HAS_DXC_API is not defined on Windows - include Engine/Base/EnginePlatformHeaders.h"
#endif

namespace sw
{
    // 안쪽 도우미도 로그를 남기므로 맨 앞에 둔다.
    namespace
    {
        struct ShaderCompilerBackendInternal
        {
#if defined( SW_PLATFORM_WINDOWS )
            /**
             * @brief FXC 의 `#include` 를 include 규칙(`ShaderIncludeResolver`)으로 푸는 ID3DInclude 입니다. 연 파일을 적어 둡니다.
             * @details 기록은 이 객체 안이다 — 컴파일 호출마다 하나를 만들어 쓰므로 병렬 컴파일에서도 서로 섞이지 않는다(전역 · static 기록 금지).
             */
            class ResolverD3DInclude final : public ID3DInclude
            {
            public:
                ResolverD3DInclude( const ShaderIncludeResolver& resolver, const ShaderCompileInput& input )
                    : _resolver{ resolver }
                    , _input{ input }
                {
                }

                STDMETHOD( Open )
                ( D3D_INCLUDE_TYPE includeType, LPCSTR pFileName, LPCVOID pParentData,
                  LPCVOID* ppData, UINT* pBytes ) override
                {
                    (void)includeType;
                    (void)pParentData;
                    const bool bInvalidIncludeArguments = pFileName == nullptr || ppData == nullptr || pBytes == nullptr;
                    if ( bInvalidIncludeArguments )
                        return E_FAIL;

                    vector<uint8>            bytes;
                    const optional<DiskPath> found = _resolver.findInclude( _input, pFileName, bytes );
                    if ( found.has_value() == false || bytes.empty() )
                        return E_FAIL;

                    uint8* pHeap = static_cast<uint8*>( Memory::allocate( bytes.size() ) );
                    if ( pHeap == nullptr )
                        return E_OUTOFMEMORY;
                    Memory::copy( pHeap, bytes.data(), bytes.size() );
                    *ppData = pHeap;
                    *pBytes = static_cast<UINT>( bytes.size() );
                    return S_OK;
                }

                STDMETHOD( Close )
                ( LPCVOID pData ) override
                {
                    if ( pData != nullptr )
                        Memory::free( const_cast<void*>( pData ) );
                    return S_OK;
                }

            private:
                const ShaderIncludeResolver& _resolver;
                const ShaderCompileInput&    _input;
            };
#endif

#if defined( SW_HAS_DXC_API )
    #if defined( SW_PLATFORM_WINDOWS )
            template <typename T>
            using DxcComPointer = Microsoft::WRL::ComPtr<T>;

            template <typename T>
            static T** getDxcAddressOf( DxcComPointer<T>& pointer )
            {
                return pointer.GetAddressOf();
            }

            template <typename T>
            static T* dxcGet( const DxcComPointer<T>& pointer )
            {
                return pointer.Get();
            }
    #elif defined( SW_PLATFORM_POSIX )
            template <typename T>
            using DxcComPointer = CComPtr<T>;

            template <typename T>
            static T** getDxcAddressOf( DxcComPointer<T>& pointer )
            {
                return &pointer;
            }

            template <typename T>
            static T* dxcGet( const DxcComPointer<T>& pointer )
            {
                return pointer;
            }
    #else
        #error "Unsupported platform"
    #endif
#endif

            /** @brief 컴파일러가 낸 글을 @p outText 에 담습니다 — 글 끝의 0(두 컴파일러 모두 크기에 넣는다)은 글이 아니다. */
            static void assignText( vector<uint8>& outText, const uint8* pData, size_t size )
            {
                outText.assign( pData, pData + size );
                while ( outText.empty() == false && outText.back() == 0 )
                {
                    outText.pop_back();
                }
            }

            /** @brief 컴퓨트 스테이지에만 넣는 매크로입니다(binding.hlsli "텍스처 읽기" 절의 RW 자원 스위치). FXC 와 그 명령줄 인자(`makeCommandLineArguments`)가 함께 쓴다. */
            static constexpr const utf8* kComputeStageMacro = "SW_STAGE_COMPUTE";
            /** @brief FXC 가 셰이더에 넣는 백엔드 매크로 이름입니다(값은 1). */
            static constexpr const utf8* kFxcBackendMacro = "DX11";
            /** @brief 웨이브 연산이 없는 형식(`ShaderTargetFormatInfo::_bNoWaveOperations`)에 컴파일러가 늘 넣는 능력 매크로입니다(값은 1). 셰이더는 API 이름 대신 이 매크로로 가른다. */
            static constexpr const utf8* kNoWaveOperationsMacro = "SW_NO_WAVE_OPS";

            /** @brief 켜는 매크로 @p pMacro 의 `NAME=1` 글입니다. DXC 인자와 FXC 명령줄 인자가 같은 상수에서 짓는다. */
            static string makeEnabledDefine( const utf8* pMacro )
            {
                string define{ pMacro };
                define.append( "=1" );
                return define;
            }
            /** @brief Tint(SPIR-V → WGSL)에 주는 인자입니다. 출력 · 입력 파일은 부르는 쪽이 뒤에 붙인다. */
            static constexpr const utf8* kArrTintArgument[] = { "--format", "wgsl", "--allow-non-uniform-derivatives", "true" };

#if defined( SW_PLATFORM_WINDOWS )
            /** @brief FXC 컴파일 플래그 하나와 같은 뜻의 fxc.exe 인자입니다. 플래그는 이 표에서만 만든다. 명령줄 확인(`py -3 -m Scripts shader-syntax-check`)이 같은 표를 읽어야 엔진과 같은 컴파일이 된다. */
            struct FxcFlagArgument
            {
                UINT        _flag;
                const utf8* _pArgument;
            };

            static constexpr FxcFlagArgument kArrFxcFlagArgument[] = {
                {    D3DCOMPILE_ENABLE_STRICTNESS, "/Ges"},
                {D3DCOMPILE_PACK_MATRIX_ROW_MAJOR, "/Zpr"},
            };

            static constexpr UINT makeFxcCompileFlags()
            {
                UINT flags = 0;
                for ( const FxcFlagArgument& row : kArrFxcFlagArgument )
                {
                    flags |= row._flag;
                }
                return flags;
            }

            /** @brief FXC 가 요청 define 말고 늘 받는 능력 매크로(값 1)입니다. 컴파일(`runFxc`)과 명령줄 인자(`makeCommandLineArguments`)가 이 한 목록을 쓴다. */
            static vector<const utf8*> makeFxcEngineMacros( ShaderStage stage )
            {
                vector<const utf8*> listMacro{ kFxcBackendMacro, kNoWaveOperationsMacro }; // FXC 를 쓰는 DX11 행은 `_bNoWaveOperations` 다
                if ( stage == ShaderStage::Compute )
                    listMacro.push_back( kComputeStageMacro );
                return listMacro;
            }

            /**
             * @brief FXC 로 @p step 을 합니다(DXBC — D3D11, 행 우선). 전처리면 @p inoutText 에 글을, 컴파일이면 @p outResult 에 바이트코드를 담습니다.
             * @param inoutText 전처리한 글 — `Preprocess` 가 쓰고 `CompilePreprocessed` 가 읽는다
             */
            [[nodiscard]] static ShaderBackendRunResult runFxc( const ShaderBackendCall& call, ShaderBackendStep step, vector<uint8>& inoutText, ShaderCompileResult& outResult )
            {
                const ShaderCompileDesc& desc         = call._desc;
                UINT                     compileFlags = makeFxcCompileFlags();
                if ( desc._bDebugCodegen != SW_FALSE )
                    compileFlags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;

                // 소스는 엔진 파일 입구로 읽는다(`D3DCompileFromFile` 은 자기 파일 API 다). 실패 로그는 readFile 이 남긴다.
                const bool bPreprocessed = step == ShaderBackendStep::CompilePreprocessed;
                if ( bPreprocessed == false && FileUtil::readFile( call._input._source, inoutText ).has_value() == false )
                    return ShaderBackendRunResult::NoOutput;

                const vector<ShaderMacroDefine> listRequestDefine = ShaderBackendCall::makeRequestDefines( desc );
                vector<D3D_SHADER_MACRO>        listMacro;
                listMacro.reserve( listRequestDefine.size() + 4 );
                for ( const utf8* pMacro : makeFxcEngineMacros( desc._stage ) )
                {
                    listMacro.push_back( { pMacro, "1" } );
                }
                for ( const ShaderMacroDefine& def : listRequestDefine )
                {
                    listMacro.push_back( { def._name.c_str(), def._value.c_str() } );
                }
                listMacro.push_back( { nullptr, nullptr } );

                ResolverD3DInclude               includeHandler( *call._pIncludeResolver, call._input );
                Microsoft::WRL::ComPtr<ID3DBlob> outputBlob;
                Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
                const utf8* const                pSourceName = call._input._source.c_str();
                HRESULT                          hr          = S_OK;
                if ( step == ShaderBackendStep::Preprocess )
                {
                    hr = D3DPreprocess( inoutText.data(), inoutText.size(), pSourceName, listMacro.data(), &includeHandler, outputBlob.GetAddressOf(), errorBlob.GetAddressOf() );
                }
                else // 전처리한 글에는 펼칠 매크로 · include 가 없다
                {
                    hr = D3DCompile( inoutText.data(), inoutText.size(), pSourceName, bPreprocessed ? nullptr : listMacro.data(), bPreprocessed ? nullptr : &includeHandler,
                                     desc._entryPoint.c_str(), call._profile.c_str(), compileFlags, 0, outputBlob.GetAddressOf(), errorBlob.GetAddressOf() );
                }
                if ( FAILED( hr ) )
                {
                    if ( errorBlob != nullptr )
                        outResult._errorMessage = static_cast<const utf8*>( errorBlob->GetBufferPointer() );
                    else
                        outResult._errorMessage = "Unknown DXBC compilation error.";
                    SW_LOG_ERROR_ID( "ShaderCompiler.DXBCFailed", "%#", outResult._errorMessage.c_str() );
                    return ShaderBackendRunResult::Rejected;
                }
                if ( outputBlob == nullptr || outputBlob->GetBufferSize() == 0 )
                    return ShaderBackendRunResult::NoOutput;
                if ( errorBlob != nullptr && errorBlob->GetBufferSize() > 0 ) // 성공해도 경고 글이 온다. 경고 목록이 가른다(`ShaderWarningPolicy`)
                    outResult._errorMessage = static_cast<const utf8*>( errorBlob->GetBufferPointer() );

                const uint8* pData = static_cast<const uint8*>( outputBlob->GetBufferPointer() );
                if ( step == ShaderBackendStep::Preprocess )
                {
                    assignText( inoutText, pData, outputBlob->GetBufferSize() );
                    return ShaderBackendRunResult::Succeeded;
                }
                outResult._bytecode.assign( pData, pData + outputBlob->GetBufferSize() );
                outResult._bSuccess = true;
                SW_LOG_TRACE_ID( "ShaderCompiler.TargetD3D11DXBCRow", "Target: D3D11 (DXBC Row-Major), Size: %# bytes", static_cast<uint32>( outResult._bytecode.size() ) );
                return ShaderBackendRunResult::Succeeded;
            }
#endif // SW_PLATFORM_WINDOWS

#if defined( SW_HAS_DXC_API )
            /**
             * @brief DXC 가 고른 include 후보를 include 규칙(`ShaderIncludeResolver::readInclude`)으로 읽어 넘기고 `LoadSource` 가 연 파일을 적는 `IDxcIncludeHandler` 입니다.
             * @details DXC 기본 처리기(`CreateDefaultIncludeHandler`)는 자기 파일 API 로 디스크를 읽는다 - 엔진 파일 입구(경로 · 진단 · 디스크 흉내)를 건너뛰므로 쓰지 않는다.
             * @details 컴파일 호출마다 하나를 만든다. 기록은 이 객체 안이고 전역 · static 이 아니라서 컴파일을 병렬로 돌려도 섞이지 않는다.
             *          전이 include 도 DXC 가 이 처리기를 거쳐 읽으므로 모두 잡힌다. 참조 수로 사는 COM 객체다 — `make_unique(...).release()` 로 만들어
             *          `Attach` 로 소유권을 `DxcComPointer` 에 넘기고, 마지막 `Release()` 가 푼다. 기록은 소유자가 살아 있는 동안 읽는다. 해석기는 컴파일 호출보다 오래 산다.
             */
            class ResolverDXCInclude final : public IDxcIncludeHandler
            {
            public:
                ResolverDXCInclude( DxcComPointer<IDxcUtils> pUtils, const ShaderIncludeResolver& resolver )
                    : _pUtils{ std::move( pUtils ) }
                    , _resolver{ resolver }
                    , _refCount{ 1 }
                {
                }

                ResolverDXCInclude( const ResolverDXCInclude& )            = delete;
                ResolverDXCInclude& operator=( const ResolverDXCInclude& ) = delete;

                HRESULT STDMETHODCALLTYPE LoadSource( LPCWSTR pFilename, IDxcBlob** ppIncludeSource ) override
                {
                    const bool bInvalidArguments = pFilename == nullptr || ppIncludeSource == nullptr || _pUtils == nullptr;
                    if ( bInvalidArguments )
                        return E_FAIL;
                    *ppIncludeSource = nullptr;
                    // DXC 는 include 폴더마다 후보 이름을 물어본다 - 없는 후보는 오류 로그 없이 실패로 돌려줘 다음 폴더로 넘어가게 한다.
                    vector<uint8>                bytes;
                    const optional<AbsolutePath> candidate = AbsolutePath::tryMake( StringUtil::utf16ToUTF8( pFilename ) ); // 상대 후보(작업 폴더 기준)는 찾지 않는다
                    const optional<DiskPath>     found     = candidate.has_value() ? _resolver.readInclude( *candidate, bytes ) : nullopt;
                    if ( found.has_value() == false )
                        return E_FAIL; // 연 파일 · 없던 후보는 include 규칙이 작업(`CookJob`)에 적었다
                    DxcComPointer<IDxcBlobEncoding> blob;
                    const HRESULT                   hr = _pUtils->CreateBlob( bytes.data(), static_cast<UINT32>( bytes.size() ), DXC_CP_UTF8, getDxcAddressOf( blob ) );
                    if ( FAILED( hr ) )
                        return hr;
                    *ppIncludeSource = blob.Detach();
                    return S_OK;
                }

                ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>( ++_refCount ); }

                ULONG STDMETHODCALLTYPE Release() override
                {
                    const uint32 remaining = _refCount.fetch_sub( 1 ) - 1;
                    if ( remaining == 0 )
                        sw_delete( this );
                    return static_cast<ULONG>( remaining );
                }

                HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void** ppOutObject ) override
                {
                    if ( ppOutObject == nullptr )
                        return E_INVALIDARG;
                    *ppOutObject          = nullptr;
                    const bool bSupported = IsEqualGUID( riid, __uuidof( IUnknown ) ) || IsEqualGUID( riid, __uuidof( IDxcIncludeHandler ) );
                    if ( bSupported == false )
                        return E_NOINTERFACE;
                    *ppOutObject = static_cast<IDxcIncludeHandler*>( this );
                    AddRef();
                    return S_OK;
                }

            private:
                DxcComPointer<IDxcUtils>     _pUtils;
                const ShaderIncludeResolver& _resolver;
                atomic<uint32>               _refCount;
            };

            /** @brief DXC 라이브러리의 `DxcCreateInstance` 주소를 찾습니다(`ShaderCompiler::findDXCCreateInstance` 가 한 번 부른다). 빌드가 DXC 를 실행 파일 옆에 둔다(배포 구성의 테스트는 TestBin) - 다른 곳을 찾아다니지 않는다. */
            static void* loadDXCCreateInstance()
            {
                const AbsolutePath libraryPath = FileUtil::getExecutablePath().getParent().join( DynamicLibrary::formatSharedLibraryName( "dxcompiler" ) );
                DynamicLibrary     library     = DynamicLibrary::loadAt( libraryPath );
                if ( library.isValid() == false )
                    return nullptr;
                void* const pCreateInstance = library.findSymbol( "DxcCreateInstance" );
                if ( pCreateInstance == nullptr )
                {
                    SW_LOG_WARNING_ID( "ShaderCompiler.LoadedButDxcCreateInstanceNot", "%# loaded but DxcCreateInstance not found", libraryPath.c_str() );
                    return nullptr;
                }
                (void)library.leakForProcessLifetime(); // 함수 정적(`findDXCCreateInstance`)이 주소를 프로세스 끝까지 쥔다
                return pCreateInstance;
            }

            /**
             * @brief SPIR-V 타깃 하나의 DXC 인자(타깃 판 · HLSL 판 · 레지스터 종류별 시프트)입니다. 타깃마다 정적 하나를 만들어 넣는 글이 정적 수명이다.
             * @details 세 타깃 모두 `-fvk-use-dx-layout` 으로 cbuffer · StructuredBuffer 를 DX 와 같은 규칙으로 패킹한다. 머티리얼 데이터 원소(g_SwMaterials)를
             *          엔진이 한 레이아웃으로 채우므로 백엔드마다 stride · 오프셋이 달라지면 안 된다(std430 은 float3 을 16 정렬).
             */
            struct SpirvArguments
            {
                static constexpr uint32 kNoShift            = ~0u; ///< 그 레지스터 종류는 시프트 인자를 넣지 않는다
                static constexpr uint32 kRegisterClassCount = 4;   ///< b · t · s · u

                wstring _targetEnv;
                wstring _arrShift[kRegisterClassCount];
                LPCWSTR _pHLSLVersion = nullptr; ///< `-HV` 값. 없으면 nullptr

                static SpirvArguments make( string_view targetEnv, const uint32 ( &arrShift )[kRegisterClassCount], LPCWSTR pHLSLVersion )
                {
                    SpirvArguments                          arguments;
                    StringBuilder<constant::buffer::kMax64> text; // 컴파일러 인자라 잘리면 안 된다 — 넘치면 힙으로 는다
                    text.appendFormat( "-fspv-target-env=%#", targetEnv );
                    arguments._targetEnv = StringUtil::utf8ToUTF16( text.c_str() );
                    for ( uint32 index = 0; index < kRegisterClassCount; ++index )
                    {
                        if ( arrShift[index] != kNoShift )
                            arguments._arrShift[index] = StringUtil::utf8ToUTF16( to_string( arrShift[index] ).c_str() );
                    }
                    arguments._pHLSLVersion = pHLSLVersion;
                    return arguments;
                }

                void appendTo( vector<LPCWSTR>& listArgument ) const
                {
                    static constexpr LPCWSTR kArrShiftOption[kRegisterClassCount] = { L"-fvk-b-shift", L"-fvk-t-shift", L"-fvk-s-shift", L"-fvk-u-shift" };
                    listArgument.push_back( L"-spirv" );
                    listArgument.push_back( _targetEnv.c_str() );
                    listArgument.push_back( L"-fvk-use-dx-position-w" );
                    listArgument.push_back( L"-fvk-use-dx-layout" );
                    if ( _pHLSLVersion != nullptr )
                    {
                        listArgument.push_back( L"-HV" );
                        listArgument.push_back( _pHLSLVersion );
                    }
                    for ( uint32 index = 0; index < kRegisterClassCount; ++index )
                    {
                        if ( _arrShift[index].empty() )
                            continue;
                        listArgument.push_back( kArrShiftOption[index] );
                        listArgument.push_back( _arrShift[index].c_str() );
                        listArgument.push_back( L"0" );
                    }
                }
            };

            /** @brief Vulkan SPIR-V 인자입니다. */
            static void appendSpirvVulkanArguments( vector<LPCWSTR>& listArgument )
            {
                // 타깃 버전은 디바이스가 요구하는 최소 버전과 같은 값이다(constant::render::kVulkanRequiredMajor · kVulkanRequiredMinor). 이 타깃(1.2)에서 DXC 는 HLSL `discard` 를
                // OpKill 로 낸다 — 셰이더는 미분 읽기를 다 마친 뒤 버린다(binding.hlsli 8-1 절).
                // 세트 0 의 binding = 레지스터 종류별 시프트 + 번호(binding_slots.hlsli 6). 셰이더는 register(b#/t#/u#) 만
                // 쓰고 [[vk::binding]] 을 적지 않는다. 파이프라인 레이아웃(VulkanRHIDevice.cpp)이 같은 값으로 만든다.
                static const SpirvArguments s_arguments = []()
                {
                    namespace vk = shaderslot::vk;
                    fixed_string<constant::buffer::kMax32> targetEnv;
                    targetEnv.assignFormat( "vulkan%#.%#", constant::render::kVulkanRequiredMajor, constant::render::kVulkanRequiredMinor );
                    return SpirvArguments::make( targetEnv.view(), { vk::kBShift, vk::kTShift, SpirvArguments::kNoShift, vk::kUShift }, nullptr );
                }();
                s_arguments.appendTo( listArgument );
            }

            /** @brief OpenGL SPIR-V 인자입니다. */
            static void appendSpirvOpenGLArguments( vector<LPCWSTR>& listArgument )
            {
                // `-HV 2018`: `&&` · `||` · 삼항을 분기 없이 양쪽을 평가하는 식으로 낸다(DX11 의 FXC 와 같은 뜻이고, 두 백엔드는 같은 에뮬 갈래를 읽는다). HLSL 2021 의 단락 평가는
                // 루프 조건 · 분기 안에 블록을 더하고, NVIDIA GL(ARB_gl_spirv)이 그 모양을 되풀이해 잘못 컴파일했다(scene_voxelize 의 루프 탈출을 지워 GPU 정지, 그림자 칸 분기).
                // GL 의 u# → SSBO binding 은 계약(SW_GL_UAV_BINDING0)이 정한다. common.hlsli 의 OPENGL 용
                // RW 버퍼 매크로가 명시 binding 을 두지 않아 이 시프트가 적용된다. b/t 는 명시 binding 이라 시프트와 무관하다(b 의 16 은 옛 값 그대로 둬 도구 지문을 바꾸지 않는다).
                static constexpr uint32     kGlBShift   = 16;
                static const SpirvArguments s_arguments = SpirvArguments::make( "vulkan1.1", { kGlBShift, SpirvArguments::kNoShift, SpirvArguments::kNoShift, shaderslot::gl::kUAVBinding0 }, L"2018" );
                s_arguments.appendTo( listArgument );
            }

            /**
             * @brief WebGPU SPIR-V 인자입니다. 바인드 그룹 0 하나에 b · t · s · u 를 띠로 나눠 둔다(`shaderslot::wgpu`). WEBGPU 는 DX11 과 같은 고정 슬롯 갈래를 쓰고
             *        루트 상수는 b2 상수 버퍼 에뮬이다(common.hlsli). 웨이브 연산을 빼는 매크로는 형식 표(`_bNoWaveOperations`)를 보고 `appendDXCTargetArguments` 가 넣는다.
             */
            static void appendSpirvWebGPUArguments( vector<LPCWSTR>& listArgument )
            {
                namespace wgpu = shaderslot::wgpu;
                // 타깃 판은 Tint 의 SPIR-V 입력이 받는 판(기억)이다 — 1.2 의 기능은 쓰지 않는다.
                static const SpirvArguments s_arguments = SpirvArguments::make( "vulkan1.1", { wgpu::kBShift, wgpu::kTShift, wgpu::kSShift, wgpu::kUShift }, nullptr );
                s_arguments.appendTo( listArgument );
            }

            /** @brief GL 패치를 후처리 표의 모양(실패를 알리는 함수)으로 부릅니다. 패치는 실패하지 않는다. */
            static expected<void> applyOpenGLPatch( vector<uint8>& inoutBytecode, [[maybe_unused]] string& inoutCompilerText )
            {
                SPIRVOpenGLPatch::apply( inoutBytecode );
                return {};
            }

            /**
             * @brief SPIR-V 를 Tint 로 WGSL 로 옮기고 둘을 한 꾸러미로 묶습니다(`WebGPUShaderContainer`). Tint 는 DXC 처럼 실행 파일 옆에 둔다(`tint` — Dawn 빌드가 낸다).
             * @details Tint 를 라이브러리로 링크하지 않는다 — 쿠커는 `dawn[tint-tools]` 가 낸 실행 파일만 쓴다(빌드가 App 옆에 두는 `sw_copy_tint_tool`, docs/agents/Platform.md 규칙). 실행 파일이 없으면 오류로 멈춘다(WGSL 없이 구울 수 없다).
             *          임시 파일은 시스템 임시 폴더에 두고 부를 때마다 새 이름을 잡는다(`reserveUniquePath`) — 병렬 쿠킹이 같은 파일을 쓰거나 지우지 않는다.
             *          `--allow-non-uniform-derivatives`: WGSL 만 미분(textureSample)을 균일 제어 흐름으로 묶는다 — HLSL · SPIR-V 에는 그 규칙이 없어 같은 셰이더가
             *          다른 백엔드에서 이미 돈다. 모듈 머리에 `diagnostic(off, derivative_uniformity)` 를 넣는다(Dawn 이 받는 표준 지시문).
             *          성공해도 Tint 출력(경고는 `파일:줄:칸 warning: 글`)을 @p inoutCompilerText 에 줄 단위로 덧붙여, DXC 경고와 함께 경고 목록(`ShaderWarningPolicy`)이 가르게 한다.
             */
            static expected<void> convertSpirvToWgsl( vector<uint8>& inoutBytecode, string& inoutCompilerText )
            {
    #if defined( SW_PLATFORM_WINDOWS )
                constexpr const utf8* kTintName = "tint.exe";
    #elif defined( SW_PLATFORM_POSIX )
                constexpr const utf8* kTintName = "tint";
    #else
        #error "Unsupported platform"
    #endif
                const AbsolutePath tintText = FileUtil::getExecutablePath().getParent().join( kTintName );
                if ( FileUtil::isRegularFile( tintText ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "Tint (SPIR-V -> WGSL) is not next to the executable - the WebGPU shader target needs it (docs/agents/Platform.md)", tintText.str() } );
                // 이름은 부를 때마다 새로 잡는다 — 같은 바이트(같은 해시)를 병렬 작업 둘이 같은 이름으로 쓰면 먼저 끝난 쪽이 지운 파일을 다른 쪽이 못 열었다
                // ("Failed to open sw_tint_<해시>.spv"). 만들기가 곧 자리 잡기(`reserveUniquePath`)라 두 작업이 같은 이름을 갖지 않는다.
                const uint64                           hash = Hash::compute( inoutBytecode.data(), inoutBytecode.size() );
                fixed_string<constant::buffer::kMax32> tintStem;
                tintStem.assignFormat( "sw_tint_%#", hash );
                const AbsolutePath spirvPath = FileUtil::reserveUniquePath( FileUtil::getTempFolder().join( tintStem ), ".spv", FileEntryKind::File );
                if ( spirvPath.empty() )
                    return unexpected( Error{ ErrorKind::ExternalFailure, "could not reserve a temporary SPIR-V file for Tint", FileUtil::getTempFolder().str() } );
                const AbsolutePath wgslPath = spirvPath.removeExtension().appendSuffix( ".wgsl" ); // 잡은 이름에서 나온다 — 다른 작업과 겹치지 않는다
                if ( FileUtil::writeFile( spirvPath, inoutBytecode.data(), inoutBytecode.size() ).has_value() == false )
                    return unexpected( Error{ ErrorKind::ExternalFailure, "could not write the SPIR-V for Tint", spirvPath.str() } );
                string         toolOutput;
                const auto     onOutput         = SW_DELEGATE_LAMBDA( ProcessOutputDelegate, [&toolOutput]( string_view line )
                            {
                    toolOutput += line;
                    toolOutput += '\n'; // 경고 목록은 줄마다 가른다
                } );
                vector<string> listTintArgument = ShaderBackendCall::makeTintArguments();
                listTintArgument.push_back( "-o" );
                listTintArgument.push_back( wgslPath.str() );
                listTintArgument.push_back( spirvPath.str() );
                const expected<int32> exitCode = Process::execute( ProcessCommand::at( tintText, std::move( listTintArgument ) ), {}, onOutput );
                vector<uint8>         wgslBytes;
                const bool            bRead = exitCode.has_value() && *exitCode == 0 && FileUtil::readFile( wgslPath, wgslBytes ).has_value();
                (void)FileUtil::removeFile( spirvPath );
                (void)FileUtil::removeFile( wgslPath );
                if ( exitCode.has_value() == false )
                    return unexpected( exitCode.error() );
                if ( bRead == false )
                {
                    StringBuilder<constant::buffer::kMax256> detailBuilder;
                    detailBuilder.appendFormat( "exit %#: %#", *exitCode, toolOutput );
                    return unexpected( Error{ ErrorKind::ExternalFailure, "Tint failed", detailBuilder.view() } );
                }
                if ( toolOutput.empty() == false )
                {
                    if ( inoutCompilerText.empty() == false && inoutCompilerText.back() != '\n' )
                        inoutCompilerText += '\n';
                    inoutCompilerText += toolOutput;
                }
                vector<uint8> container;
                WebGPUShaderContainer::pack( inoutBytecode, string_view( reinterpret_cast<const utf8*>( wgslBytes.data() ), wgslBytes.size() ), container );
                inoutBytecode = std::move( container );
                return {};
            }

            /** @brief 백엔드 하나의 DXC 쪽 일입니다. 행 순서는 `RHIBackend` 와 같습니다. 새 백엔드는 이 표와 `ShaderTargetFormatInfo` 에 한 줄씩이고, 후처리(GL 패치 · 앞으로의 Tint)도 여기에 적습니다. */
            struct DxcTargetRow
            {
                LPCWSTR _pBackendDefine;                                                                        ///< 셰이더가 백엔드를 가르는 매크로
                void ( *_pfnAppendArguments )( vector<LPCWSTR>& listArgument );                                 ///< 형식별 인자. 없으면 nullptr
                expected<void> ( *_pfnPostProcess )( vector<uint8>& inoutBytecode, string& inoutCompilerText ); ///< 나온 바이트코드 후처리. 없으면 nullptr. 실패하면 그 이유. 성공해도 도구 경고 글을 @p inoutCompilerText 에 덧붙인다
                const utf8* _pLogName;                                                                          ///< 로그 이름
                uint8       _bNativeBindless : 1;                                                               ///< 네이티브 bindless 텍스처 배열을 쓴다(common.hlsli SW_NATIVE_BINDLESS). DX12 는 t0 space1 무제한 배열(버퍼는 space0 슬롯), Vulkan 은 세트 1 배열(버퍼는 세트 0 의 시프트된 binding)
            };

            static const DxcTargetRow& getDxcTargetRow( RHIBackend format )
            {
                static const auto kArrDxcTargetRow = makeKeyedEnumTable<RHIBackend, DxcTargetRow>( {
                    {RHIBackend::DirectX11,                                                    { L"DX11=1", nullptr, nullptr, "D3D11 (DXBC)", 0 }},
                    {RHIBackend::DirectX12,                                          { L"DX12=1", nullptr, nullptr, "D3D12 (DXIL Row-Major)", 1 }},
                    {   RHIBackend::Vulkan,        { L"VULKAN=1", &appendSpirvVulkanArguments, nullptr, "Vulkan (SPIR-V, Vulkan API target)", 1 }},
                    {   RHIBackend::OpenGL,       { L"OPENGL=1", &appendSpirvOpenGLArguments, &applyOpenGLPatch, "OpenGL (SPIR-V vulkan1.1)", 0 }},
                    {   RHIBackend::WebGPU, { L"WEBGPU=1", &appendSpirvWebGPUArguments, &convertSpirvToWgsl, "WebGPU (SPIR-V -> WGSL, Tint)", 0 }},
                } );
                SW_ASSERT( format < RHIBackend::Count );
                return kArrDxcTargetRow[format];
            }

            /** @brief 타깃(SPIR-V 레이아웃 · 레지스터 시프트, 타깃 매크로)과 스테이지에 따른 DXC 인자를 더합니다. 넣는 글은 모두 정적 수명입니다. */
            static void appendDXCTargetArguments( const ShaderCompileDesc& desc, vector<LPCWSTR>& listArgument )
            {
                const DxcTargetRow& target = getDxcTargetRow( desc._targetFormat );
                listArgument.push_back( L"-Zpr" ); // 행 우선 행렬(FXC 의 D3DCOMPILE_PACK_MATRIX_ROW_MAJOR 와 같다)
                if ( target._pfnAppendArguments != nullptr )
                    target._pfnAppendArguments( listArgument );

                listArgument.push_back( L"-D" );
                listArgument.push_back( target._pBackendDefine );
                if ( target._bNativeBindless != 0 )
                {
                    listArgument.push_back( L"-D" );
                    listArgument.push_back( L"SW_BINDLESS=1" );
                }
                if ( ShaderTargetFormatTable::find( desc._targetFormat )->_bNoWaveOperations != 0 )
                {
                    // 요청 define 의 같은 이름은 makeRequestDefines 가 뺀다.
                    static const wstring s_noWaveOperations = StringUtil::utf8ToUTF16( makeEnabledDefine( kNoWaveOperationsMacro ).c_str() );
                    listArgument.push_back( L"-D" );
                    listArgument.push_back( s_noWaveOperations.c_str() );
                }
                if ( desc._stage == ShaderStage::Compute )
                {
                    static const wstring s_computeStage = StringUtil::utf8ToUTF16( makeEnabledDefine( kComputeStageMacro ).c_str() );
                    listArgument.push_back( L"-D" );
                    listArgument.push_back( s_computeStage.c_str() );
                }
            }

            /**
             * @brief DXC 로 @p step 을 합니다(DXIL · SPIR-V). 전처리면 @p inoutText 에 글을, 컴파일이면 @p outResult 에 바이트코드(OpenGL 이면 내장 변수를 바꾼 것)를 담습니다.
             * @details 생성 · 소스 읽기 · 인자 · 컴파일 · 결과 읽기의 순서가 곧 의미이고 인자 글의 수명이 이 함수 안이라 더 나누지 않는다.
             * @param inoutText 전처리한 글 — `Preprocess` 가 쓰고 `CompilePreprocessed` 가 읽는다
             */
            [[nodiscard]] static ShaderBackendRunResult runDXC( const ShaderBackendCall& call, ShaderBackendStep step, vector<uint8>& inoutText, ShaderCompileResult& outResult )
            {
                const ShaderCompileDesc&  desc                = call._desc;
                const ShaderCompileInput& input               = call._input;
                const string&             profile             = call._profile;
                DxcCreateInstanceProc     fnDXCCreateInstance = reinterpret_cast<DxcCreateInstanceProc>( ShaderCompiler::findDXCCreateInstance() );
                if ( fnDXCCreateInstance == nullptr )
                {
                    SW_LOG_ERROR_ID( "ShaderCompiler.DxcCreateInstanceUnavailableLibdxcompilerNot", "DxcCreateInstance unavailable (libdxcompiler not loaded)" );
                    return ShaderBackendRunResult::NoOutput;
                }

    #if defined( SW_SANITIZER_THREAD )
                // libdxcompiler 는 계측되지 않은 서드파티라 TSan 이 그 안의 원자 연산 · 지연 초기화 동기화(ManagedStatic · 락 객체 게시)를 보지 못한다.
                // 병렬 쿠킹의 컴파일이 겹치면 DXC 안에서 할당한 블록을 다른 스레드가 해제하는 것으로 보여 경쟁 9 건이 난다(2026-10-25 CI TSan).
                // 억제 목록은 libc 프레임만 남은 보고를 못 맞추고 엔진 콜백의 진짜 경쟁까지 가리므로, 이 구성에서만 DXC 호출을 직렬로 돌려 선후를 TSan 이 보게 한다.
                // 다른 구성은 그대로 병렬이다. 이 구성에서는 DXC 안쪽의 경쟁을 검사하지 않는다.
                // libdxcompiler 를 부르는 다른 자리 `ShaderReflectionDx`(DXIL 리플렉션)는 Windows 전용 파일이고 TSan 구성은 리눅스 전용(Sanitizer.cmake)이라 그 구성에 없다.
                // 리눅스에서 DXIL 리플렉션을 켜면 이 직렬화를 두 호출처가 함께 쓰는 한 함수로 올린다(뮤텍스를 하나 더 두면 서로를 막지 못한다).
                static mutex      s_mutexDXCSerial;
                ScopedLock<mutex> dxcSerialLock{ s_mutexDXCSerial };
    #endif

                DxcComPointer<IDxcUtils>     utils;
                DxcComPointer<IDxcCompiler3> compiler;
                HRESULT                      hrInit = fnDXCCreateInstance( CLSID_DxcUtils, IID_PPV_ARGS( getDxcAddressOf( utils ) ) );
                if ( SUCCEEDED( hrInit ) )
                    fnDXCCreateInstance( CLSID_DxcCompiler, IID_PPV_ARGS( getDxcAddressOf( compiler ) ) );
                else
                    SW_LOG_ERROR_ID( "ShaderCompiler.DxcCreateInstanceCLSIDDxcUtilsFailed", "DxcCreateInstance(CLSID_DxcUtils) failed: 0x%#", hrInit );
                if ( utils == nullptr || compiler == nullptr )
                    return ShaderBackendRunResult::NoOutput;

                DxcComPointer<IDxcIncludeHandler> includeHandler;
                includeHandler.Attach( make_unique<ResolverDXCInclude>( utils, *call._pIncludeResolver ).release() );

                // 소스는 엔진 파일 입구로 읽는다(DXC `LoadFile` 은 자기 파일 API 다). 실패 로그는 readFile 이 남긴다.
                const wstring wPath         = StringUtil::utf8ToUTF16( input._source.c_str() );
                const bool    bPreprocessed = step == ShaderBackendStep::CompilePreprocessed;
                if ( bPreprocessed == false && FileUtil::readFile( input._source, inoutText ).has_value() == false )
                    return ShaderBackendRunResult::NoOutput;

                wstring wEntryPoint = StringUtil::utf8ToUTF16( desc._entryPoint.c_str() );
                wstring wProfile    = StringUtil::utf8ToUTF16( profile.c_str() );

                // 인자 글의 수명: 아래 지역 벡터(경로 · 매크로)와 정적 글이 Compile 이 끝날 때까지 산다.
                const vector<ShaderMacroDefine> listRequestDefine = ShaderBackendCall::makeRequestDefines( desc );
                vector<LPCWSTR>                 listArgument;
                vector<wstring>                 listDefineArgument;
                listDefineArgument.reserve( listRequestDefine.size() );

                listArgument.push_back( wPath.c_str() );
                listArgument.push_back( L"-E" );
                listArgument.push_back( wEntryPoint.c_str() );
                listArgument.push_back( L"-T" );
                listArgument.push_back( wProfile.c_str() );

                vector<wstring> listIncludeDirW;
                listIncludeDirW.reserve( input._listIncludeRoot.size() );
                for ( const DiskPath& dir : input._listIncludeRoot )
                {
                    listIncludeDirW.push_back( StringUtil::utf8ToUTF16( dir.c_str() ) );
                    listArgument.push_back( L"-I" );
                    listArgument.push_back( listIncludeDirW.back().c_str() );
                }

                appendDXCTargetArguments( desc, listArgument );

                for ( const ShaderMacroDefine& def : listRequestDefine )
                {
                    if ( bPreprocessed ) // 전처리한 글에는 펼칠 매크로가 없다
                        break;
                    StringBuilder<constant::buffer::kMax256> defineBuilder;
                    defineBuilder.appendFormat( "%#=%#", def._name, def._value );
                    listDefineArgument.push_back( StringUtil::utf8ToUTF16( defineBuilder.c_str() ) );
                    listArgument.push_back( L"-D" );
                    listArgument.push_back( listDefineArgument.back().c_str() );
                }

                // 디버그 코드젠은 빌드 구성이 아니라 요청이 정한다 (ShaderCompileDesc::_bDebugCodegen).
                if ( desc._bDebugCodegen != SW_FALSE )
                {
                    listArgument.push_back( L"-Zi" );
                    listArgument.push_back( L"-Od" );
                }

                if ( step == ShaderBackendStep::Preprocess )
                    listArgument.push_back( L"-P" );

                DxcBuffer sourceBuffer{};
                sourceBuffer.Ptr      = inoutText.data();
                sourceBuffer.Size     = inoutText.size();
                sourceBuffer.Encoding = DXC_CP_UTF8;

                DxcComPointer<IDxcResult> compileResult;
                HRESULT                   hrCompile = compiler->Compile(
                    &sourceBuffer,
                    listArgument.data(),
                    static_cast<uint32>( listArgument.size() ),
                    dxcGet( includeHandler ),
                    IID_PPV_ARGS( getDxcAddressOf( compileResult ) ) );
                if ( FAILED( hrCompile ) )
                {
                    SW_LOG_ERROR_ID( "ShaderCompiler.DXCCompilerCompileFailed", "DXC compiler->Compile failed with HRESULT: 0x%#", hrCompile );
                    return ShaderBackendRunResult::NoOutput;
                }

                HRESULT status = S_OK;
                compileResult->GetStatus( &status );

                DxcComPointer<IDxcBlobUtf8> errors;
                compileResult->GetOutput( DXC_OUT_ERRORS, IID_PPV_ARGS( getDxcAddressOf( errors ) ), nullptr );
                // 성공해도 경고 글이 담긴다. 받아 줄지는 경고 목록(`ShaderWarningPolicy`)이 컴파일러 위에서 가른다.
                if ( errors != nullptr && errors->GetStringLength() > 0 )
                    outResult._errorMessage = errors->GetStringPointer();
                if ( FAILED( status ) )
                {
                    SW_LOG_ERROR_ID( "ShaderCompiler.DXCFailed", "%#", outResult._errorMessage.c_str() );
                    return ShaderBackendRunResult::Rejected;
                }

                DxcComPointer<IDxcBlob> shaderBlob;
                compileResult->GetOutput( step == ShaderBackendStep::Preprocess ? DXC_OUT_HLSL : DXC_OUT_OBJECT, IID_PPV_ARGS( getDxcAddressOf( shaderBlob ) ), nullptr );
                if ( shaderBlob == nullptr || shaderBlob->GetBufferSize() == 0 )
                    return ShaderBackendRunResult::NoOutput;

                const uint8* pData = static_cast<const uint8*>( shaderBlob->GetBufferPointer() );
                if ( step == ShaderBackendStep::Preprocess )
                {
                    assignText( inoutText, pData, shaderBlob->GetBufferSize() );
                    return ShaderBackendRunResult::Succeeded;
                }
                outResult._bytecode.assign( pData, pData + shaderBlob->GetBufferSize() );
                const auto           pfnPostProcess = getDxcTargetRow( desc._targetFormat )._pfnPostProcess;
                const expected<void> postProcessed  = pfnPostProcess != nullptr ? pfnPostProcess( outResult._bytecode, outResult._errorMessage ) : expected<void>{};
                if ( postProcessed.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> errorBuilder;
                    errorBuilder.appendFormat( "%#", postProcessed.error() );
                    outResult._errorMessage = string( errorBuilder.view() );
                    SW_LOG_ERROR_ID( "ShaderCompiler.PostProcessFailed", "%# (%#)", outResult._errorMessage.c_str(), desc._source.c_str() );
                    outResult._bytecode.clear();
                    return ShaderBackendRunResult::Rejected;
                }
                outResult._bSuccess = true;
                SW_LOG_TRACE_ID( "ShaderCompiler.Target", "Target: %#", getDxcTargetRow( desc._targetFormat )._pLogName ); // Trace 를 컴파일하지 않는 구성은 인자를 평가하지 않는다(SW_LOG_DISCARDED)
                return ShaderBackendRunResult::Succeeded;
            }

#endif // SW_HAS_DXC_API
        };
    } // namespace
} // namespace sw

namespace sw
{
    const utf8* ShaderBackendCall::getTargetProfile( ShaderStage stage, RHIBackend targetFormat )
    {
        const ShaderStageInfo&              info    = ShaderStageInfo::find( stage );
        const ShaderTargetFormatInfo* const pFormat = ShaderTargetFormatTable::find( targetFormat );
        if ( pFormat != nullptr && pFormat->_tool == ShaderCompilerTool::Fxc )
            return info._pProfileSm5 != nullptr ? info._pProfileSm5 : ShaderStageInfo::find( ShaderStage::Vertex )._pProfileSm5;
        return info._pProfileSm6;
    }

    vector<ShaderMacroDefine> ShaderBackendCall::makeRequestDefines( const ShaderCompileDesc& desc )
    {
        const ShaderTargetFormatInfo* const pFormat        = ShaderTargetFormatTable::find( desc._targetFormat );
        const bool                          bNoWaveIsFixed = pFormat != nullptr && pFormat->_bNoWaveOperations != 0;
        vector<ShaderMacroDefine>           listRequestDefine;
        listRequestDefine.reserve( desc._listDefine.size() );
        for ( const ShaderMacroDefine& def : desc._listDefine )
        {
            const bool bFixedNoWaveDefine = bNoWaveIsFixed && def._name == ShaderCompilerBackendInternal::kNoWaveOperationsMacro;
            if ( def._name.empty() || bFixedNoWaveDefine )
                continue;
            listRequestDefine.push_back( def );
        }
        return listRequestDefine;
    }

    vector<string> ShaderBackendCall::makeCommandLineArguments( ShaderStage stage, RHIBackend targetFormat )
    {
        using Internal = ShaderCompilerBackendInternal;
        vector<string>                      listArgument;
        const ShaderTargetFormatInfo* const pFormat = ShaderTargetFormatTable::find( targetFormat );
        if ( pFormat == nullptr )
            return listArgument;
        if ( pFormat->_tool == ShaderCompilerTool::Fxc )
        {
#if defined( SW_PLATFORM_WINDOWS )
            listArgument.push_back( "fxc" );
            listArgument.push_back( "/T" );
            listArgument.push_back( getTargetProfile( stage, targetFormat ) );
            for ( const Internal::FxcFlagArgument& row : Internal::kArrFxcFlagArgument )
            {
                listArgument.push_back( row._pArgument );
            }
            for ( const utf8* pMacro : Internal::makeFxcEngineMacros( stage ) )
            {
                listArgument.push_back( "/D" );
                listArgument.push_back( Internal::makeEnabledDefine( pMacro ) );
            }
#endif
            return listArgument;
        }
#if defined( SW_HAS_DXC_API )
        listArgument.push_back( "dxc" );
        listArgument.push_back( "-T" );
        listArgument.push_back( getTargetProfile( stage, targetFormat ) );
        ShaderCompileDesc desc{};
        desc._stage        = stage;
        desc._targetFormat = targetFormat;
        vector<LPCWSTR> listWide;
        Internal::appendDXCTargetArguments( desc, listWide );
        for ( const LPCWSTR pWide : listWide )
        {
            string text; // 인자는 모두 ASCII 다(정적 글 · 숫자)
            for ( const wchar_t* pChar = pWide; *pChar != 0; ++pChar )
            {
                text.push_back( static_cast<utf8>( *pChar ) );
            }
            listArgument.push_back( std::move( text ) );
        }
#endif
        return listArgument;
    }

    vector<string> ShaderBackendCall::makeTintArguments()
    {
        vector<string> listArgument;
        for ( const utf8* pArgument : ShaderCompilerBackendInternal::kArrTintArgument )
        {
            listArgument.push_back( pArgument );
        }
        return listArgument;
    }

#if defined( SW_PLATFORM_WINDOWS )
    uint64 ShaderBackendCall::getFxcLibraryHash()
    {
        static const uint64 s_hash = []
        {
            const HMODULE hModule = ::GetModuleHandleW( D3DCOMPILER_DLL_W );
            wstring       modulePath;
            vector<uint8> bytes;
            const bool    bRead = hModule != nullptr && PlatformFileUtil::tryGetModuleFilePath( hModule, modulePath ) &&
                               FileUtil::readFile( FileUtil::toDiskPath( StringUtil::utf16ToUTF8( modulePath.c_str() ) ), bytes ).has_value() && bytes.empty() == false;
            if ( bRead == false )
            {
                SW_LOG_ERROR_ID( "ShaderCompiler.FxcVersionUnreadable", "The loaded d3dcompiler library could not be read - DXBC compiles skip the shader cache" );
                return uint64( 0 );
            }
            return ContentHash::computeBytes( bytes );
        }();
        return s_hash;
    }
#endif

    ShaderBackendRunResult ShaderBackendCall::run( ShaderBackendStep step, vector<uint8>& inoutText, ShaderCompileResult& outResult ) const
    {
        const ShaderTargetFormatInfo* const pTargetInfo = ShaderTargetFormatTable::find( _desc._targetFormat );
        if ( pTargetInfo != nullptr && pTargetInfo->_tool == ShaderCompilerTool::Fxc )
        {
#if defined( SW_PLATFORM_WINDOWS )
            return ShaderCompilerBackendInternal::runFxc( *this, step, inoutText, outResult );
#elif defined( SW_PLATFORM_POSIX )
            // DXBC 를 낼 수 있는 건 FXC(d3dcompiler) 뿐이고 그건 Windows 전용이다. 이 타깃이 DXC 로 흘러가면 vs_5_0 같은 SM5 프로파일을
            // 모른다며 "invalid profile vs_5_0" 로 죽는다. 그 메시지로는 "이 플랫폼엔 D3D11 이 없다" 는
            // 진짜 이유가 드러나지 않아 부르는 쪽이 환경 문제와 셰이더 문제를 구분하지 못한다.
            outResult._errorMessage = "DXBC (D3D11) target is unavailable on this platform (requires Windows D3DCompiler).";
            return ShaderBackendRunResult::Rejected;
#else
    #error "Unsupported platform"
#endif
        }
#if defined( SW_HAS_DXC_API )
        return ShaderCompilerBackendInternal::runDXC( *this, step, inoutText, outResult );
#else
        return ShaderBackendRunResult::NoOutput;
#endif
    }

    void* ShaderCompiler::findDXCCreateInstance()
    {
#if defined( SW_HAS_DXC_API )
        static void* const s_pCreateInstance = ShaderCompilerBackendInternal::loadDXCCreateInstance();
        return s_pCreateInstance;
#else
        return nullptr;
#endif
    }
} // namespace sw
