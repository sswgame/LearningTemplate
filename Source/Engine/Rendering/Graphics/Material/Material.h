/**
 * @file Material.h
 * @brief XML 머티리얼 에셋을 정의합니다. 부모를 가리키는 자식 머티리얼(`_base`)이 UE 의 MaterialInstanceConstant · Unity 의 Material Variant 자리입니다.
 * @details
 *  - 머티리얼은 프로퍼티 스키마, `_defaultValue`, 퍼뮤테이션을 가진다.
 *  - 실행 중 값은 MaterialInstance(UE 의 MaterialInstanceDynamic)가 덮어쓴다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Constants.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderBinding.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderVersion.h"
#include "Engine/Rendering/Graphics/Material/MaterialTextureLoad.h"
#include "Engine/Rendering/Graphics/Texture/TextureLoadOperation.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class RHIBackend : uint32;
    enum class ReloadResult : uint8;

    struct float4;
    struct AssetComposer;
    struct ShaderBufferInfo;
    struct ShaderCompileResult;
    struct ShaderReflectionData;

    class AssetLoadOperation;
    class IRHIDevice;
    class MaterialInstance;
    template <typename TOwner>
    class RHIRenderResourceListener;
    class MaterialParameterCollection;

    /// @brief 셰이더 퍼뮤테이션과 패킹한 머티리얼 바이트를 가진 머티리얼 에셋입니다. 게임 스레드 객체입니다.
    /*
     * 스레드 규칙(언리얼 `UMaterial` / `FMaterialRenderProxy` 분리): 이 객체는 게임 스레드만 고치고 읽는다. 렌더 스레드는 이 객체를 보지 않고,
     * 값이 바뀔 때마다 만드는 불변 사본(`MaterialRenderSnapshot`)과 렌더 쪽 객체(`MaterialRenderProxy`)만 스냅샷으로 받는다(`updateRenderBinding`).
     * 예전에는 한 객체가 속성 목록과 상수 버퍼를 함께 가져, 렌더 스레드의 초기화가 게임 스레드가 읽는 속성 목록을 고쳤다(데이터 경합).
     *
     * enable_shared_from_this 인 이유는 렌더 패킷(GPUScene 스냅샷)이 이 객체의 소유권을 함께 싣기 위해서다.
     * 렌더 스레드는 씬을 못 보고 패킷만 받는데, 게임 스레드가 오브젝트를 지우거나 인스턴스를 바꾼 뒤에도
     * 큐에 남은 패킷(링 깊이만큼)이 이 머티리얼을 역참조한다. 소유권이 패킷을 따라가면 그 구간이 사라진다.
     * 그래서 렌더에 실리는 Material 은 반드시 shared_ptr 로 소유되어야 하고, 반드시 create() 로 만든다.
     * shared_ptr 의 제어 블록(소멸 코드)은 make_shared 를 부른 쪽 DLL 에 있다. 게임 모듈이 만든 머티리얼을
     * 엔진(GPUScene 스냅샷)이 마지막까지 가지고 있다가 모듈이 언로드된 뒤 놓으면 이미 없는 코드로 뛰어든다.
     * create() 는 Engine.dll 안에서 만들므로 누가 마지막에 놓든 안전하다.
     */
    REFLECT( DevReflect )
    class SW_API Material final : public enable_shared_from_this<Material>
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 머티리얼 파일의 확장자입니다. 에디터 종류 등록(`Editor/AssetTypeActions`)이 이 값을 씁니다. */
        static constexpr string_view kExtension = ".material";
        /** @brief 머티리얼 파일의 접미사입니다(쿠킹하지 않는다). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };

        /**
         * @brief 생성 키입니다. create() 만 만들 수 있습니다.
         * @details 생성자가 이 키를 요구하므로 `make_shared<Material>()` 도 스택의 `Material x;` 도 컴파일되지 않는다.
         *          모든 Material 이 Engine 안에서 shared_ptr 로 만들어진다는 것을 컴파일러가 보장한다. 그래서 렌더 패킷이
         *          소유권을 가질 수 있고, 제어 블록이 모듈 DLL 에 있는 일이 없다. 린트가 아니라 타입이 지킨다.
         */
        using CreateKey = OwnerKey<Material>;
        /** @brief 머티리얼 에셋 종류입니다(등록은 `MaterialCache.cpp` 의 `SW_ASSET_TYPE`). 판 0. */
        static constexpr AssetTypeDesc kAssetType{ "Material", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };
        /** @brief create() 전용 생성자입니다. 키 없이는 만들 수 없습니다. */
        explicit Material( const CreateKey& );
        /** @brief 빈 머티리얼을 Engine.dll 안에서 shared_ptr 로 만듭니다. Material 을 얻는 유일한 방법입니다. */
        static shared_ptr<Material> create();
        /** @brief GPU 버퍼와 비동기 로드를 정리합니다. */
        ~Material();

        /** @brief 복사를 금지합니다. */
        Material( const Material& ) = delete;
        /** @brief 대입을 금지합니다. */
        Material& operator=( const Material& ) = delete;
        /** @brief 이동을 금지합니다. */
        Material( Material&& ) = delete;
        /** @brief 이동 대입을 금지합니다. */
        Material& operator=( Material&& ) = delete;

        /**
         * @brief 머티리얼 파일과 그것이 가리키는 것(부모 · 파라미터 묶음 · @p backend 의 셰이더 레이아웃)의 읽기를 요청합니다(게임 스레드). 끝난 뒤의 `finishLoad` 가 입힌다.
         * @details 리플렉션은 바이트코드에서 나와, 캐시에 없는 셰이더(그래프 창의 미리보기)는 컴파일까지 든다. 게임 스레드가 그 자리에서 구하면 프레임이 멈춘다
         *          (언리얼도 머티리얼 셰이더 맵을 컴파일 워커가 짓고 게임 스레드는 끝난 것만 받는다). 결정적 실행 · 쿠킹은 이 자리에서 끝난다(`AssetLoadOperation::startLoad`).
         *          그동안 머티리얼은 앞 판 그대로다. 진행 중인 앞 요청은 버린다.
         * @param backend     비었으면 셰이더 레이아웃은 구하지 않는다(붙은 장치가 없는 다시 읽기).
         * @param bEditedFile 고친 파일이다 — 굽지 않은 셰이더 변형이어도 컴파일을 허락한다.
         */
        void requestLoad( const AssetID& assetID, const optional<RHIBackend>& backend, TaskExecutionThread placement, bool bEditedFile );
        /** @brief 진행 중이거나 끝났지만 아직 입히지 않은 로드입니다(`requestLoad`). 없으면 nullptr 입니다. */
        [[nodiscard]] shared_ptr<AssetLoadOperation> findLoad() const;
        /**
         * @brief 끝난 로드(`findLoad` 가 `Pending` 이 아닐 때)를 입히고 @p pDevice 에 올립니다(텍스처 요청, 셰이더 레이아웃 맞추기 — 게임 스레드). 상수 버퍼는 렌더 스레드의 프록시가 만든다.
         * @details 읽지 못했으면 `Failed` 이고 앞 판이 있으면 그대로 둔다(언리얼 리임포트도 실패하면 옛 에셋을 둔다). 장치가 없으면 읽은 것을 버리고 `NotTracked` 다.
         */
        [[nodiscard]] ReloadResult finishLoad( IRHIDevice* pDevice );
        /** @brief 파일을 읽어 올리며 남긴 바이트입니다(프로퍼티 표 · 변형 · 글 — `ScopedAllocationMeter`, 배포본은 0). 메모리 보고가 다른 스레드에서 읽을 수 있어 원자다. */
        uint64 getLoadedBytes() const { return _loadedBytes.load( std::memory_order_relaxed ); }
        /** @brief (디바이스 통보 — `_renderResourceListener`) 빌린 텍스처를 살아 있는 디바이스의 캐시에 돌려줍니다. */
        void releaseRHI( IRHIDevice* pRHI );
        /** @brief (디바이스 통보 — `_renderResourceListener`) 디바이스가 이미 없을 때 부릅니다. 텍스처 참조만 놓습니다. */
        void clearRHI( IRHIDevice* pDevice );
        /** @brief (디바이스 통보 — `_renderResourceListener`) 읽어 둔 정의로 새 디바이스에 다시 올립니다(파일은 읽지 않고 텍스처만 새로 빌린다). */
        [[nodiscard]] bool initRHI( IRHIDevice* pDevice );
        /**
         * @brief 초기화(파일 읽기, 텍스처 요청, 셰이더 레이아웃 맞추기) 상태입니다(캐시의 줄이 잠금 아래에서 읽으므로 원자다). 그릴 수 있는 것은 `Ready` 뿐입니다.
         * @details `Idle` → (`MaterialCache::acquire`) `Pending` → (게임 스레드의 `initializePending`) `Ready` | `Failed`. 디바이스가 사라지면 `Ready` · `Pending` 은 `Idle` 로 돌아가고 `Failed` 는 남습니다.
         *          패킷 빌더는 `Ready` 가 아닌 머티리얼의 배치를 만들지 않습니다.
         */
        AsyncLoadState getInitState() const { return _initState.load( std::memory_order_acquire ); }
        /** @brief 초기화 상태를 정합니다. 초기화 결과는 `finishLoad` 가, 요청은 `MaterialCache::acquire` 가 씁니다. */
        void setInitState( AsyncLoadState state ) { _initState.store( state, std::memory_order_release ); }
        /**
         * @brief 렌더 스레드에 건널 (프록시, 지금 값의 불변 사본)입니다(게임 스레드). 값(바이트, stride, 텍스처 슬롯)이 바뀐 뒤 처음 부를 때만 사본을 새로 만든다.
         * @details 장면 빌더가 프레임마다 배치 · 원소에 싣는다(`GPUMaterialRegistry::refreshMaterialBindings`). 사본은 불변이라 렌더 스레드가 잠금 없이 읽는다.
         *          머티리얼 밖 입력은 @p inputs 에서만 읽는다(`MaterialRenderInputs` — 장면 빌더가 건너뛸지 비교한 같은 값).
         */
        MaterialRenderBinding updateRenderBinding( const MaterialRenderInputs& inputs );
        /**
         * @brief 그리기 전 동기화입니다. 레이아웃을 셰이더에 맞추고(`ensureShaderLayout`) 묶음 값을 다시 패킹한다. 텍스처 번호는 받을 일이 없다(캐시가 같은 번호를 다시 묶는다).
         * @details 이 머티리얼을 직접 그리는 `updateRenderBinding` 과, 부모 바이트를 복사하는 `MaterialInstance::updateRenderBinding` 이 함께 부른다. 예전에는 직접 그릴 때만 불러,
         *          인스턴스로만 그리는 머티리얼(색만 바꾼 식생 구간)은 로드 중 텍스처(회색) 번호를 끝까지 쥐었다. 바뀐 것이 없으면 비교만 해 매 프레임 불러도 싸다.
         */
        void syncRenderState( const MaterialRenderInputs& inputs );
        /** @brief 텍스처를 빌린 디바이스입니다(초기화 전이면 nullptr). 인스턴스가 덮어쓴 텍스처를 같은 디바이스로 요청한다. */
        IRHIDevice* findRHIDevice() const { return _pRHIDevice; }

        /** @brief 에셋 id 의 머티리얼을 로드합니다(팩 · 소스 트리). */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /**
         * @brief 디스크 파일에서 머티리얼을 로드합니다. 에셋 id 로 풀지 않고 팩을 보지 않습니다(`XMLDocument::loadFromFile`).
         * @details 소스 트리를 디스크로 훑은 쿠커 · 테스트용입니다 — 콘텐츠 루트 안 절대 경로를 `loadFromFile` 에 넣으면 팩 전용 구성이 거절합니다.
         */
        [[nodiscard]] bool loadFromFile( const AbsolutePath& diskPath );
        /** @brief 파일로 저장합니다. */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
        /** @brief 현재 디스크립터를 XML 문자열로 만듭니다. */
        string saveToString() const;
        /** @brief XML 텍스트에서 머티리얼을 로드합니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText );
        /**
         * @brief 낡은 머티리얼들의 레이아웃을 한 번에 맞춥니다(셰이더 핫 리로드 · 매니페스트로 리플렉션 세대가 바뀐 뒤 전체 맞추기).
         * @details 리플렉션(`reflectMaterialSchema`, 셰이더 캐시 조회)은 `EngineThreadAccess::parallelFor` 로 나눠 구하고, 맞추기(프로퍼티 · 바이트 · 오류 로그)는
         *          부르는 스레드가 @p listMaterial 차례대로 한다 — 결과와 로그 차례가 하나씩 맞출 때와 같다. 같은 머티리얼이 여럿 있으면 처음 것만 본다.
         *          게임 스레드만 부르고, 나눠 도는 동안 부르는 쪽은 기다리므로 머티리얼을 고치는 쪽이 없다. 디바이스가 없는 머티리얼은 건너뛴다.
         */
        static void ensureShaderLayouts( const vector<Material*>& listMaterial, const MaterialRenderInputs& inputs );
        /** @brief 리플렉션 전의 오프셋(없으면 HLSL 규칙으로 차례대로 쌓은 값)으로 프로퍼티를 패킹 CB 에 다시 씁니다. 못 쓴 값은 그 칸만 0 으로 남는다. */
        void rebuildPackedBuffer();
        /** @brief 이 머티리얼이 요청한 텍스처의 캐시 열쇠(`AssetIndex::toCacheKey` 를 요청 때 한 번 구한 것)를 @p outListKey 끝에 덧붙입니다(텍스처 밉 요청 우선순위가 프레임마다 쓴다). 뷰는 다음 슬롯 변경까지만 유효하다. */
        void collectTextureCacheKeys( vector<string_view>& outListKey ) const;
        /**
         * @brief 머티리얼 텍스처의 백엔드 SRV 인덱스를 서수 순서로 @p pOutSRV 의 [0, @p slotCount) 에 씁니다. 서수는 텍스처 프로퍼티의 차례(빈 칸 포함)이고 빈 칸 · 없는 칸은 kInvalidDescriptorIndex 다.
         *        머티리얼 사본과 인스턴스 사본(`MaterialInstance::fillTextureSlots`)이 같이 쓴다.
         * @details 네이티브 bindless 가 없는 백엔드(DX11, GL, WebGPU)에서 엔진이 이 순서대로 t16..t31 에 바인딩한다.
         *          그 백엔드에서 MaterialCB 에 실리는 값은 SRV 인덱스가 아니라 이 배열의 서수다. 셰이더 변형은 그 칸 수(`getTextureSlotCount`)만 선언한다(웹).
         */
        void copyTextureSRVs( RHITextureSRVIndex* pOutSRV, uint32 slotCount ) const;
        /**
         * @brief 텍스처 프로퍼티 `name` 이 슬롯 목록(`copyTextureSRVs`)의 몇 번째인지 반환합니다. 텍스처가 비어 있는 프로퍼티도 자리를 가진다.
         *        그런 텍스처 프로퍼티가 없으면(또는 텍스처를 아직 풀지 않았으면) 비어 있습니다.
         * @details 인스턴스가 같은 프로퍼티의 텍스처를 덮어쓸 때 같은 슬롯을 쓰려고 묻는다(`MaterialInstance::findTextureSlot`).
         */
        optional<uint32> findTextureSlot( const hashed_string& name ) const;
        /**
         * @brief 머티리얼 스키마 리플렉션(`reflectMaterialSchema`)을 컴파일하는 define 목록입니다. 텍스처 칸 수(`MATERIAL_TEXTURE_COUNT`)와 `_alwaysDefines` 입니다.
         * @details 쿠커가 이 목록으로 레이아웃 변형을 굽고 런타임이 같은 목록으로 찾는다. 칸 수가 없으면 웹 머티리얼 셰이더가 #error 로 진다(material_shader.hlsli).
         *          `_alwaysDefines` 는 모든 변형에 붙어 원소 구조체의 칸을 바꾸므로(`MATERIAL_TEAM_MASK` · `MATERIAL_UV_OFFSET`) 빠지면 선언한 프로퍼티가 셰이더에 없다고 나온다.
         *          품질 · 스위치 define 까지 넣지 않는 것은 품질 상한이 레이아웃을 흔들고 겹 엽 조합의 G버퍼 #error 가 리플렉션을 막기 때문이다(그 조합은 TestMaterialLibrary 가 데이터로 본다).
         */
        vector<string> getShaderLayoutDefines() const;
        /**
         * @brief 런타임 스위치(`bShaderFeature="0"`)를 켜거나 끕니다. 바꿨거나 이미 그 상태면 true 입니다.
         * @details 선언하지 않은 이름과 에셋 상태만 쿠킹되는 스위치(`bShaderFeature="1"`)는 모든 빌드에서 오류로 거절한다 — 받으면 Dev 는 실시간 컴파일이 가리고
         *          Shipping 에서만 바이너리가 없어 물체가 사라진다(유니티 shader_feature 를 런타임에 켠 것과 같은 결함). 쿠커 · 미리 만들기는 런타임 스위치의 모든 조합을
         *          같은 함수(`collectRuntimeSwitchVariants`)로 만든다.
         */
        [[nodiscard]] bool setStaticSwitch( const hashed_string& name, bool bEnabled );
        /**
         * @brief `setStaticSwitch` 가 바꾼 스위치를 읽은 파일의 상태로 되돌리고 되돌린 수를 돌려줍니다. 게임 스레드가 부릅니다.
         * @details 캐시의 머티리얼은 프로세스 수명이라 게임 인스턴스가 끝날 때 되돌리지 않으면 다음 인스턴스가 바뀐 변형으로 시작한다(`MaterialCache::resetGameInstanceValues`).
         */
        uint32 restoreFileValues();
        /**
         * @brief 런타임 스위치 조합마다의 define 목록과 그 퍼뮤테이션 해시를 냅니다(지금 상태 포함, 같은 목록은 한 번). 런타임 스위치가 상한을 넘으면 오류를 남기고 지금 상태만 냅니다.
         * @details 머티리얼을 바꾸지 않는다 — `setStaticSwitch` 뒤 `getCachedShaderDefines` · `getPermutationHash` 가 낼 값과 같다(같은 정의 함수 `computeShaderDefines`).
         *          쿠커(`ShaderCookRequestCollector`)와 런타임 PSO 미리 만들기(`MaterialCache` → `FramePSOManager::warmPinnedMaterialPSOs`)가 같은 조합을 쓴다.
         */
        void collectRuntimeSwitchVariants( vector<vector<string>>& outListDefine, vector<uint64>& outListPermutationHash ) const;
        /**
         * @brief 플랫폼 · 품질 단계의 상한 둘을 정합니다. 머티리얼 품질 @p level(`RenderSettings::_materialQualityLevel`)과 셰이더 LOD @p maxShaderLOD(`RenderSettings::_maxShaderLOD`)다.
         * @details define 값은 에셋 값과 상한 중 낮은 쪽이다(`MaterialPermutation::appendQualityDefines` · `appendShaderLODDefine`). 엔진 머티리얼은 캐시가 정한다
         *          (`MaterialCache::setQualityCap`, 품질 단계를 바꾸면 쥔 머티리얼 모두). 쿠커는 상한마다 바꿔 가며 변형을 모은다.
         *          캐시 밖에서 만든 머티리얼(도구 · 테스트)은 `Epic` · `kNoShaderLODCap` 라 에셋 값 그대로다. 바뀌면 퍼뮤테이션 변경으로 적는다.
         */
        void setQualityCap( MaterialQualityLevel level, uint32 maxShaderLOD );
        /** @brief 머티리얼 품질 상한입니다(`setQualityCap`). */
        MaterialQualityLevel getQualityLevel() const { return _qualityLevel; }
        /** @brief 셰이더 LOD 상한입니다(`setQualityCap`). */
        uint32 getMaxShaderLOD() const { return _maxShaderLOD; }

        /** @brief 디스크립터를 반환합니다. */
        MaterialDef& getDesc() { return _desc; }
        /** @brief 퍼뮤테이션 디스크립터를 반환합니다. */
        const MaterialPermutationDef& getPermutations() const { return _desc._permutations; }
        /** @brief 퍼뮤테이션 디스크립터를 반환합니다. */
        MaterialPermutationDef& getPermutations() { return _desc._permutations; }
        /** @brief 프로퍼티 목록을 반환합니다. */
        const vector<MaterialProperty>& getProperties() const { return _data._listProperty; }
        /** @brief 패킹된 상수 버퍼를 반환합니다. */
        const vector<uint8>& getBuffer() const { return _data._bytes; }
        /**
         * @brief 렌더 값이 바뀔 때마다 오르는 세대입니다(바이트의 값 · 레이아웃 · 크기, 텍스처 슬롯).
         * @details 인스턴스는 부모 바이트의 복사본을 가지고 있어, 이 값이 바뀌면 다시 복사한다(`MaterialInstance::updateRenderBinding`). 렌더 사본도 이 값으로 낡았는지 본다.
         */
        uint32 getBufferGeneration() const { return _bufferGeneration.get(); }
        /**
         * @brief 정의(XML)를 다시 읽을 때마다 오르는 세대입니다(`applyDefinition` — 에셋 다시 읽기 · 에디터 미리보기). 0 은 아직 읽지 않음이다.
         * @details 인스턴스의 정의 캐시가 이 값으로 낡았는지 본다(`MaterialInstance::refreshCachedDefines`). 부모 퍼뮤테이션 해시만 보면 부모 자신의 define 은 같고
         *          인스턴스가 덮은 칸의 뜻만 바뀐 다시 읽기(덮은 스위치의 키워드 이름 · 키워드 칸 선언)를 놓친다 — 언리얼 MaterialInstance 가 부모 변경 때 다시 캐시하는 자리.
         */
        uint32 getLoadGeneration() const { return _loadGeneration; }
        /** @brief @p inoutHandle 이 지금 배치의 것이 아니면 @p name 으로 다시 찾고, 그 프로퍼티를 돌려줍니다. 없는 이름이면 nullptr 입니다. */
        const MaterialProperty* resolveProperty( const hashed_string& name, MaterialParameterHandle& inoutHandle ) const;
        /** @brief 이름으로 프로퍼티를 찾습니다. */
        const MaterialProperty* findProperty( const hashed_string& name ) const;
        /** @brief 이름으로 프로퍼티를 찾습니다. */
        MaterialProperty* findProperty( const hashed_string& name );
        /**
         * @brief 프로퍼티의 원시 데이터(패킹한 CB 바이트)를 반환합니다. 없거나 CB 에 없는 칸(Keyword)이거나 [오프셋, 오프셋 + @p sizeBytes) 가 바이트 밖이면 nullptr 입니다.
         * @details 레이아웃 오류로 바이트를 비운 머티리얼(`discardBytesAfterLayoutError`)도 `Ready` 로 남아 크기를 보지 않으면 빈 벡터 밖을 읽는다.
         */
        const void* getParameterData( const hashed_string& name, uint32 sizeBytes ) const;
        /** @brief 캐시된 셰이더 define 을 반환합니다. */
        const vector<string>& getCachedShaderDefines() const;
        /**
         * @brief 셰이더 키워드(define 이름) @p keyword 가 이 머티리얼의 변형에 켜져 있으면 true 입니다(유니티 `Material.IsKeywordEnabled`). `NAME=VALUE` 는 이름으로 본다.
         * @details 정적 스위치 · 멀티 컴파일 · 표면 모델 · 늘 켜는 define 이 낸 목록(`getCachedShaderDefines`)을 본다 — 쿠킹한 변형의 define 과 같아 배포에서도 같은 답이다.
         *          스위치 이름이 아니라 그 스위치가 내는 키워드를 묻는다. 실행 중 바꾼 스위치는 인스턴스가 답한다(`MaterialInstance::isKeywordEnabled`).
         */
        [[nodiscard]] bool isKeywordEnabled( string_view keyword ) const;
        /**
         * @brief 정의 @p desc · 프로퍼티 @p listProperty 의 머티리얼이 퍼뮤테이션 정의 @p permutationDesc · 품질 상한 @p qualityLevel · 셰이더 LOD 상한 @p maxShaderLOD 로 낼 define 목록(정렬)을 만듭니다(`getCachedShaderDefines` 의 본문).
         * @details 값을 받는 정적 함수다. 읽기(`readDefinition`)가 입히기 전의 새 정의로 기능 조합을 판정하고, 인스턴스는 런타임 스위치를 덮은 사본과 부모의 상한을 넘긴다.
         */
        static void computeShaderDefines( const MaterialDef& desc, const vector<MaterialProperty>& listProperty, const MaterialPermutationDef& permutationDesc, MaterialQualityLevel qualityLevel,
                                          uint32 maxShaderLOD, vector<string>& outListDefine );
        /** @brief define 목록의 퍼뮤테이션 해시입니다. define 부분은 `ShaderCooker::computePermutationHash` 이고 렌더 칸 해시를 섞는다(`getPermutationHash` 와 같은 규칙). */
        uint64 computePermutationHash( const vector<string>& listDefine ) const;
        /**
         * @brief 런타임 스위치(`bShaderFeature="0"`)를 모두 끈 기본 변형의 define 목록(정렬)입니다. 런타임 스위치가 상한을 넘으면 에셋 상태 그대로입니다(그 조합만 쿠킹된다).
         * @details 변형 PSO 를 만드는 동안 배치를 이 변형으로 대신 그린다(`GPUShaderPermutation::_basePermutation`). 쿠커 · 미리 만들기가 모으는 조합에 들어 있어(`collectRuntimeSwitchVariants` 의 모두 끔) 배포에도 있다.
         */
        void computeBaseShaderDefines( vector<string>& outListDefine ) const;
        /** @brief 퍼뮤테이션 해시를 반환합니다. define 에 렌더 상태 · 그리기 순서를 섞은 값이라 PSO 변형과 배치가 그것으로 갈린다. */
        uint64 getPermutationHash() const;
        /**
         * @brief 스위치 · 멀티컴파일을 바꾸기 직전의 퍼뮤테이션 해시입니다. define 을 처음 만들기 전이면 0 입니다.
         * @details 새 변형 PSO 를 빌더가 만드는 동안 그 배치를 직전 변형으로 그리게 한다(`GPUShaderPermutation::_fallbackPSOHash`) — 사라짐 대신 한두 프레임 늦은 전환.
         */
        uint64 getPreviousPermutationHash() const;
        /** @brief 셰이더 경로를 반환합니다. */
        const string& getShaderPath() const { return _desc._shaderPath; }

        /**
         * @brief 셰이더 경로를 바꾸고 경로 해시 캐시를 무효화합니다.
         * @details `getDesc()._shaderPath` 를 직접 쓰면 캐시가 옛 경로를 계속 가지고 있다. 경로를
         *          바꾸는 곳은 여기를 쓴다.
         */
        void setShaderPath( string_view shaderPath );

        /**
         * @brief 셰이더 경로의 해시입니다(`setShaderPath` 가 경로를 바꿀 때 다시 계산합니다).
         * @details GPUScene 이 배치 키를 만들 때 인스턴스마다 부른다.
         */
        uint64 getShaderPathHash() const { return _shaderPathHash; }
        /** @brief 머티리얼 이름을 반환합니다. */
        const string& getName() const { return _desc._name; }
        /**
         * @brief `requestLoad` 가 받은 에셋 id 의 해시(FNV1a64, 대소문자 무시)입니다. 에셋에서 읽지 않은 머티리얼은 0 입니다.
         * @details 실행 · 주소 · 로드 차례와 무관한 값이라 불투명 배치 정렬이 머티리얼 사이 차례를 이것으로 정한다(`GPUSceneBuilder::SortKey::compareDrawOrder`).
         */
        uint64 getAssetIDHash() const { return _assetIDHash; }
        /**
         * @brief GPUScene 머티리얼 데이터 버퍼(g_SwMaterials)의 원소 stride 입니다. 셰이더 리플렉션의 구조 버퍼 원소 크기입니다.
         * @details 0 이면 셰이더가 SW_MATERIAL_BEGIN/END 를 쓰지 않는다(레거시 MaterialCB). 백엔드마다 다를 수 있다.
         */
        uint32 getElementStride() const { return _elementStride; }
        /** @brief 배치 목록 분류입니다(`alphaMode="Blend"` 면 반투명). */
        BlendMode getBlendMode() const { return _desc._alphaMode == MaterialAlphaMode::Blend ? BlendMode::Transparent : BlendMode::Opaque; }
        /** @brief 그리기 순서입니다(작은 것부터). 배치 나누기와 반투명 정렬의 첫 키입니다. */
        int32 getRenderQueue() const { return _desc._renderQueue; }
        /** @brief 불투명 그리기 띠입니다 — 덮은 렌더 상태가 정한다(`RenderStateOverride::classifyOpaqueDrawOrder`). 정렬의 첫 키이고 차례(`getRenderQueue`)는 띠 안의 순서다. */
        OpaqueDrawOrder getOpaqueDrawOrder() const { return _desc._renderStateOverride.classifyOpaqueDrawOrder(); }
        /**
         * @brief 반투명 앞에 떠 둔 장면 색 사본을 읽는 굴절 머티리얼이면 true 입니다(`MATERIAL_REFRACTION` — 물 · 유리, scene_refraction.hlsli).
         * @details 반투명 정렬의 첫 띠다 — 사본 뒤에 그린 반투명은 사본에 없어 굴절 면이 먼저 그려져야 그 위에 얹힌다(유니티 HDRP 의 굴절 앞 · 뒤 반투명 자리).
         *          반투명(`Blend`) 밖에서는 로드 오류다 — 언리얼이 불투명의 SceneColor · Refraction 을 컴파일 오류로 막는 자리.
         */
        bool usesSceneColorCopy() const { return _desc._permutations.hasAlwaysDefine( kMaterialRefractionDefine ); }
        /**
         * @brief 메시가 그려질 머티리얼입니다 — 자기 머티리얼, 없으면 인스턴스의 부모, 그래도 없으면 씬 기본. 렌더러와 복셀러가 이 한 벌로 고른다.
         * @details 인스턴스 부모가 씬 기본보다 먼저다 — 뒤집히면 인스턴스만 붙은 메시의 배치가 두 머티리얼이 섞인 상태(원소 바이트는 인스턴스, 레이아웃은 기본)가 된다.
         */
        [[nodiscard]] static Material* resolveDrawMaterial( Material* pOwn, const MaterialInstance* pInstance, Material* pSceneDefault );
        /** @brief 패스의 렌더 상태 위에 덮는 칸입니다. */
        const RenderStateOverride& getRenderStateOverride() const { return _desc._renderStateOverride; }

    private:
        /** @brief 워커가 읽는 정의와 셰이더 레이아웃 하나입니다(`requestLoad`, 몸통은 cpp). */
        class DefinitionLoad;

        /** @brief 파일 글에서 읽은 정의 한 벌입니다. 머티리얼에 입히기 전의 새 값이라 워커에서 만든다. */
        struct Definition
        {
            MaterialDef                                     _desc{};
            vector<MaterialProperty>                        _listProperty{};
            vector<shared_ptr<MaterialParameterCollection>> _listCollection{}; ///< 묶음을 가리키는 프로퍼티 차례의 묶음(못 읽은 칸은 nullptr). 파일 로드만 채우고, 글 입구는 비워 첫 동기화가 읽는다
        };

        /// @brief 런타임 머티리얼 데이터입니다(패킹 버퍼와 프로퍼티 — 프로퍼티의 정본은 여기 하나다, 저장도 이것을 쓴다).
        struct Data
        {
            vector<MaterialProperty> _listProperty;
            vector<uint8>            _bytes;
        };

        /** @brief 글 @p xmlText 를 새 정의로 읽습니다. 파일은 에셋 id 를 실은 문맥(`withAsset`)을, 글 입구는 id 없는 문맥을 넘긴다. 머티리얼을 만지지 않아 어느 스레드에서든 부른다. 상한 둘은 낼 수 있는 변형을 검사할 때 쓴다. 틀렸으면 이유를 남기고 비어 있습니다. */
        [[nodiscard]] static optional<Definition> readDefinition( string_view xmlText, string_view sourceLabel, const AssetComposer& context, MaterialQualityLevel qualityLevel, uint32 maxShaderLOD );
        /** @brief @p assetID 의 파일을 새 정의로 읽습니다(`loadFromAsset` · `requestLoad` 가 함께 쓴다). 못 읽으면 비어 있습니다. */
        [[nodiscard]] static optional<Definition> readAssetDefinition( const AssetID& assetID, MaterialQualityLevel qualityLevel, uint32 maxShaderLOD );
        /** @brief 읽은 정의를 이 머티리얼에 입힙니다(게임 스레드). */
        void applyDefinition( Definition&& definition );
        /** @brief 입힌 정의를 @p device 에 올립니다(텍스처 요청, 셰이더 레이아웃 맞추기). 첫 로드와 장치 교체(`initRHI`)가 함께 쓰고, 결과를 초기화 상태로 남긴다. @p pLoad 의 레이아웃이 지금 셰이더의 것이면 그것을 쓴다. */
        [[nodiscard]] bool bindToDevice( IRHIDevice& device, const DefinitionLoad* pLoad );

        /** @brief 부모와 상관없이 모든 칸을 적은 XML 입니다 — `saveToString` 이 이것과 부모의 같은 글을 맞대 차이만 남긴다. */
        string saveFullToString() const;
        /** @brief 있는 프로퍼티를 스키마 멤버에 맞춰 오프셋 · 크기 · 셰이더 타입을 받습니다. 없거나 크기가 맞지 않는 프로퍼티가 있으면 false 입니다. */
        [[nodiscard]] bool matchPropertiesToSchema( const ShaderBufferInfo& schema );
        /** @brief 레이아웃 오류 뒤 바이트와 stride 를 비운다 — 틀린 바이트(적지 않은 칸의 0)가 GPU 에 올라가지 않게 한다. */
        void discardBytesAfterLayoutError();
        /**
         * @brief 구한 리플렉션 @p pReflection 으로 레이아웃을 맞추고 "맞췄다" 를 표시합니다(`ensureShaderLayout` · `ensureShaderLayouts` 의 뒷단).
         * @param pReflection 얻지 못했으면 nullptr 다 — 오류를 남기고 바이트를 비운다.
         */
        [[nodiscard]] bool applyShaderLayout( RHIBackend backend, const MaterialRenderInputs& inputs, const ShaderReflectionData* pReflection );

        /** @brief 프로퍼티 목록이 바뀐 뒤 이름 표(`_listPropertyName`)를 다시 만듭니다. */
        void rebuildPropertyNames();
        /** @brief 읽은 프로퍼티 @p listProperty 를 런타임 상태로 받고 배치 · 바이트를 다시 쌓습니다. */
        void applyProperties( vector<MaterialProperty>&& listProperty );
        /** @brief 프로퍼티의 묶음 칸으로 묶음 목록을 다시 만듭니다(값은 다음 동기화에 받는다). @p listCollection 은 `Definition::_listCollection` 이다. */
        void rebuildCollectionBindings( const vector<shared_ptr<MaterialParameterCollection>>& listCollection );
        /** @brief 묶음의 세대나 배치가 바뀐 프로퍼티 칸에 지금 값을 씁니다(`syncRenderState`). 프로퍼티의 파일 값(`_value`)은 그대로라 저장에 런타임 값이 섞이지 않는다. 그래서 직접 그리는 길과 인스턴스가 부모 바이트를 복사하는 길이 함께 따른다. */
        void syncParameterCollections();
        /**
         * @brief 색 공간 알림이 늦게 온 렌더 타깃 텍스처의 번호를 표지와 함께 다시 담습니다(`syncRenderState`, `_bAwaitingColorSpace` 일 때만).
         * @details 알림이 오면 완료 감시(`pollTextureColorSpace`)가 이 머티리얼을 변경 기록에 적어 다음 맞추기가 여기로 온다. 인스턴스의 덮어쓴 텍스처와 같은 길이다.
         */
        void syncTextureDisplaySignals();
        /** @brief 셰이더의 머티리얼 스키마가 든 리플렉션을 `getShaderLayoutDefines` 로 구합니다(픽셀 스테이지, 없으면 정점 스테이지). 셰이더 캐시가 든 한 벌이고, 얻지 못하면 nullptr 입니다. */
        [[nodiscard]] shared_ptr<const ShaderReflectionData> reflectMaterialSchema( RHIBackend targetFormat ) const;
        /**
         * @brief 프로퍼티의 오프셋과 크기대로 바이트 버퍼를 다시 채웁니다. 리플렉션 동기화와 `rebuildPackedBuffer` 가 같은 경로를 씁니다.
         * @param minimumByteSize 셰이더가 선언한 크기입니다. 프로퍼티가 그 밖으로 나가면 그만큼 늘리고, 끝은 상수 버퍼 정렬(`kConstantBufferAlignment`)로 맞춥니다.
         */
        void packPropertiesIntoBytes( uint32 minimumByteSize );
        /** @brief resolveTextureAssets 가 빌린 텍스처를 캐시에 반환합니다. */
        void releaseTextureAssets();
        /**
         * @brief 셰이더 리플렉션에 맞춰 프로퍼티 목록을 조정합니다.
         * @return 모든 프로퍼티를 셰이더 칸에 맞췄고, 셰이더 구조체의 필드를 머티리얼이 모두 적었으면 true 입니다. 스키마가 없거나 적지 않은 필드가 있으면
         *         오류를 남기고 false 입니다 — 적지 않은 칸을 0 으로 두고 넘어가지 않는다(텍스처 인덱스의 0 은 첫 실제 텍스처다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool syncPropertiesFromReflection( const ShaderReflectionData& reflectionData );
        /**
         * @brief @p backend 의 셰이더 리플렉션(g_SwMaterials 원소 레이아웃)으로 프로퍼티 오프셋과 원소 stride 를 맞춥니다.
         * @details 이미 맞춰져 있으면(`isShaderLayoutSynced`) 아무것도 하지 않는다. 게임 스레드만 부른다 — 초기화(`finishLoad`)와 렌더 사본을 만들기 직전
         *          (`updateRenderBinding`, 다시 로드 · 셰이더 핫 리로드 뒤). 렌더 스레드는 맞춘 결과를 사본(`MaterialRenderSnapshot`)으로만 받는다.
         *          셰이더 리플렉션 세대는 @p inputs 에서 읽는다(`MaterialRenderInputs`).
         * @return 원소 stride 를 얻었고 동기화가 성공했으면(`syncPropertiesFromReflection`) true 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool ensureShaderLayout( RHIBackend backend, const MaterialRenderInputs& inputs );
        /**
         * @brief 프로퍼티 오프셋과 stride 가 지금 이 백엔드의 셰이더 레이아웃에 맞춰져 있는지 나타냅니다.
         * @details 다시 로드하면(`loadFromDetachedText`, 에셋 핫 리로드, 에디터 미리보기) XML 순서로 다시 쌓이므로 풀리고, 셰이더 리플렉션 캐시가
         *          비워지면(다시 쿠킹, 라이브 셰이더 편집) 낡은 값이 된다. 마지막으로 맞춘 백엔드와 다른 백엔드로 물어도 false 다.
         *          리플렉션을 얻지 못한 시도도 "맞춰 봤다" 로 기록한다. 매 프레임 같은 오류를 내지 않기 위해서다.
         */
        FUNCTION( TestCallable )
        bool isShaderLayoutSynced( RHIBackend backend, const MaterialRenderInputs& inputs ) const;
        /** @brief 이름으로 찾은 프로퍼티 값을 텍스트로 설정합니다. 렌더 스레드는 다음 스냅샷의 사본으로 받는다. */
        FUNCTION( TestCallable )
        bool setParameter( const hashed_string& name, string_view value );
        /** @brief 텍스처 프로퍼티에 셰이더가 읽는 값(네이티브 bindless 는 SRV 번호, 에뮬은 칸 서수)을 설정합니다. 저작 값(`_value`)은 바꾸지 않아 저장에 번호가 들지 않는다. 텍스처 프로퍼티가 아니면 false 입니다. */
        FUNCTION( TestCallable )
        bool setTextureParameter( const hashed_string& name, uint32 shaderTextureIndex );
        /**
         * @brief Texture2D 프로퍼티 중 assetPath 가 있는 것을 TextureCache 에서 빌려 SRV 인덱스를 패킹합니다.
         * @details 장치에 올릴 때(`bindToDevice`) 부른다(CB 가 있어야 인덱스가 GPU 에 올라간다). releaseRHI 와 clearRHI 가 releaseTextureAssets 로 되돌린다.
         *          못 읽은 텍스처는 엔진의 누락 텍스처 체커를 빌린다. 체커마저 못 읽으면 오류를 남기고 false 다(흰색으로 대신하지 않는다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool resolveTextureAssets( IRHIDevice* pRHI );
        /** @brief 담은 텍스처 가운데 색 공간 알림을 기다리는 렌더 타깃이 있으면 true 입니다(`Texture2D::isAwaitingColorSpace`). 완료 감시(`MaterialPendingLoadTracker`)가 묻는다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool hasTextureAwaitingColorSpace() const;
        /** @brief 텍스처 칸 수(텍스처 프로퍼티 수, 칸 상한 `shaderslot::kMaterialTextureCount` 까지)입니다. 셰이더 define `MATERIAL_TEXTURE_COUNT` 의 값이다. */
        FUNCTION( TestCallable )
        uint32 getTextureSlotCount() const;
        /** @brief 이름의 자리를 찾습니다. 없는 이름이면 번호가 무효인 자리입니다(세대는 채운다 — 같은 배치에서 다시 찾지 않게). */
        FUNCTION( TestCallable )
        MaterialParameterHandle findParameter( const hashed_string& name ) const;
        /** @brief 자리 @p handle 의 프로퍼티입니다. 무효이거나 배치가 바뀌어 낡았으면 nullptr 입니다. */
        FUNCTION( TestCallable )
        const MaterialProperty* findPropertyByHandle( const MaterialParameterHandle& handle ) const;
        /**
         * @brief 퍼뮤테이션 해시에 섞을 렌더 칸의 해시입니다(`MaterialInstance` 도 부모의 것을 섞는다). 덮는 칸이 없고 순서가 기본이면 0 입니다 — 0 은 섞지 않아 기본 머티리얼의 해시 · 배치 순서가 그대로다.
         */
        FUNCTION( TestCallable )
        uint64 getRenderPropertiesHash() const;
        /** @brief float32 파라미터를 읽습니다. */
        FUNCTION( TestCallable )
        bool tryGetScalarParameter( const hashed_string& name, float32& outValue ) const;

    private:
        /** @brief 프로퍼티 하나와 머티리얼 파라미터 묶음의 연결입니다. */
        struct CollectionBinding
        {
            hashed_string                           _property{};
            hashed_string                           _parameter{};
            string                                  _path{};
            shared_ptr<MaterialParameterCollection> _collection{};
            MaterialParameterHandle                 _handle{};               ///< 프로퍼티의 자리 — 배치가 바뀌면 다시 찾고 다시 쓴다(배치를 다시 쌓으면 칸이 파일 값으로 돌아간다)
            uint32                                  _appliedGeneration{ 0 }; ///< 마지막으로 패킹한 묶음 세대(묶음의 세대는 1 부터다)
            uint8                                   _bFailed{ SW_FALSE };    ///< 묶음 · 이름이 틀렸다. 오류는 한 번 남겼고 파일의 값으로 그린다
        };

        /** @brief 텍스처 프로퍼티 칸 하나입니다. 이름 · SRV · 요청 · 빌린 대신 텍스처가 한 칸에 같이 다닌다(차례를 맞춰야 하는 나란한 목록을 두지 않는다). */
        struct TextureSlot
        {
            hashed_string       _name{};                         ///< 프로퍼티 이름(인스턴스가 같은 칸을 덮어쓴다)
            RHITextureSRVIndex  _srv{ kInvalidDescriptorIndex }; ///< 백엔드 SRV 인덱스(에뮬 백엔드의 칸 바인딩용). 빈 칸은 kInvalidDescriptorIndex
            MaterialTextureLoad _load{};                         ///< 프로퍼티의 텍스처. 준비되면 참조를, 늦게 실패하면 누락 체커를 가리키는 번호를 쥔다. 번호를 받지 못했으면 비운다
            TextureHandle       _standIn{};                      ///< 로드가 번호를 내지 못한 칸이 대신 그리는 누락 체커
            string              _cacheKey{};                     ///< 프로퍼티 경로의 `AssetIndex::toCacheKey`(요청 때 한 번 구한다, 빈 칸이면 비어 있다) — 스트리밍 요구가 프레임마다 다시 정규화하지 않게 쥔다
        };

        /** @brief `requestLoad` 가 받은 에셋 경로입니다. 디바이스가 바뀌면 이 경로만으로 스스로 복원합니다. */
        string _assetPath;
        uint64 _assetIDHash; /**< `getAssetIDHash` — `_assetPath` 와 함께 쓴다. */
        PROPERTY( NoSave )
        MaterialDef                              _desc;
        Data                                     _data;
        atomic<AsyncLoadState>                   _initState{ AsyncLoadState::Idle }; /**< 캐시의 줄이 잠금 아래에서 읽는다. */
        uint32                                   _renderDataGeneration;              /**< `_renderData` 를 만들 때의 `_bufferGeneration`. */
        shared_ptr<MaterialRenderProxy>          _renderProxy;                       /**< 렌더 스레드 쪽 객체(상수 버퍼). 렌더 스레드만 고친다. */
        shared_ptr<const MaterialRenderSnapshot> _renderData;                        /**< 마지막으로 만든 불변 사본(`updateRenderBinding`). */
        uint32                                   _elementStride;                     /**< g_SwMaterials 원소 stride(리플렉션). 0이면 구조 버퍼 머티리얼이 아니다. */
        MaterialRenderVersion                    _bufferGeneration;                  /**< 렌더 값(바이트, stride, 텍스처 슬롯)이 바뀔 때마다 오른다(`bump` — 전역 번호도 오른다, `MaterialRenderVersion`). 인스턴스 복사본과 렌더 사본이 낡았는지 확인한다. */
        uint32                                   _loadGeneration;                    /**< `getLoadGeneration` */
        uint32                                   _layoutGeneration;                  /**< `getLayoutGeneration` */
        uint32                                   _shaderLayoutCacheGeneration;       /**< 레이아웃을 맞출 때의 ShaderReflectionLibrary 캐시 세대 */
        RHIBackend                               _shaderLayoutBackend;               /**< 레이아웃을 맞춘 백엔드. `_bShaderLayoutSynced` 일 때만 의미가 있다. */
        IRHIDevice*                              _pRHIDevice;
        shared_ptr<DefinitionLoad>               _definitionLoad;        ///< `requestLoad` 가 낸 로드. `finishLoad` 가 받아 비운다
        atomic<uint64>                           _loadedBytes;           ///< `getLoadedBytes`
        vector<TextureSlot>                      _listTextureSlot;       ///< 텍스처 프로퍼티 칸(자리 = 서수, 빈 칸 포함). `resolveTextureAssets` 가 채우고 `releaseTextureAssets` 가 비운다
        vector<CollectionBinding>                _listCollectionBinding; ///< 묶음을 가리키는 프로퍼티(`MaterialParameterCollection`)
        vector<hashed_string>                    _listToggledSwitchName; ///< 지금 상태가 읽은 파일과 다른 런타임 스위치(`setStaticSwitch` 가 더하고 뺀다, 다시 읽으면 빈다)
        vector<hashed_string>                    _listPropertyName;      ///< `_data._listProperty` 와 같은 순서의 이름. `findProperty` 가 프로퍼티마다 intern 하지 않고 정수로 비교한다

        mutable MaterialDefineCache _defineCache;
        uint64                      _shaderPathHash;          ///< `getShaderPathHash`
        uint32                      _maxShaderLOD;            ///< `setQualityCap`
        MaterialQualityLevel        _qualityLevel;            ///< `setQualityCap`
        uint8                       _bShaderLayoutSynced : 1; /**< ensureShaderLayout 이 맞췄다(백엔드와 캐시 세대와 함께 본다). 다시 로드하면 풀린다. */
        uint8                       _bAwaitingColorSpace : 1; /**< 색 공간 알림을 기다리는 렌더 타깃을 담았다. `syncTextureDisplaySignals` 가 표지를 다시 정할 때까지 켜져 있다. */
        [[maybe_unused]] uint8      _reservedMaterial    : 6;

        /** @brief 디바이스 수명 통보를 받아 위 `releaseRHI` · `clearRHI` · `initRHI` 로 넘긴다(상속 대신 멤버 — 이 헤더가 RHI 를 include 하지 않는다). 마지막 멤버라 먼저 사라진다. */
        unique_ptr<RHIRenderResourceListener<Material>> _renderResourceListener;
    };

    /**
     * @brief 여러 머티리얼을 가진 메시의 구간 하나와 그 머티리얼입니다(임포터가 glTF 머티리얼마다 구간을 만든다 — 구간 이름이 머티리얼 이름이다).
     * @details 메시를 구간마다 그리는 식생 · 소품 흩뿌리기(`FoliageMesh`)가 함께 쓴다(언리얼 Static Mesh 의 머티리얼 슬롯 덮어쓰기).
     */
    REFLECT()
    struct SW_API MeshSectionMaterial
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Mesh section name (the imported material name, e.g. leaves_normaltree)" )
        string _sectionName{};
        PROPERTY( Tooltip = "Material of this section" )
        AssetRef<Material> _materialPath;
    };
} // namespace sw
