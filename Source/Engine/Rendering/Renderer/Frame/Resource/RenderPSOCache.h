/**
 * @file RenderPSOCache.h
 * @brief FrameRenderer 가 만든 PSO 의 저장소입니다: 엔진 패스 PSO, 출력 포맷별 PSO(Present, Canvas), 머티리얼 퍼뮤테이션 변형과 그 바인딩 레이아웃.
 * @details 만드는 일은 하지 않습니다. PSO 를 만드는 데는 파이프라인 XML, 디바이스, 씬 배치가 필요하고 그것은 FrameRenderer 의
 *          일입니다(`FramePSOManager`). 여기는 "만든 것을 어디에 두고, 누가 소유하고, 어떤 순서로 해제하는가"만 압니다.
 *          해제 순서(변형 → 패스 PSO)도 이 타입이 지킵니다.
 *
 *          삽입과 조회는 기록 시작 전에만 일어납니다 — 드로우는 기록 전에 푼 표(`FramePSOManager::populateBatchPSOTable`)를 잠금 없이 읽습니다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineState.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHIDevice;
    struct MaterialPSOKey;
    struct RHIPipelineStateDesc;
    class ShaderBindingLayout;
    class ShaderBindingLayoutCache;
    struct ShaderBindingSlot;
    class Subscription;

    /**
     * @class RenderPSOCache
     * @brief PSO 와 레이아웃의 소유자입니다. 해제 순서와 뮤텍스가 여기 한 곳에 있습니다.
     */
    REFLECT( DevReflect )
    class SW_API RenderPSOCache
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @struct MaterialPSOEntry
         * @brief (패스, 머티리얼 퍼뮤테이션, 뷰 모드) 하나에 대응하는 PSO 와 그 준비 상태입니다. 값은 `makeBuilding` · `ready` · `makeFailed` 로만 만듭니다.
         * @details `_owned` 가 비고 `_pso` 만 있으면 패스 PSO 그대로입니다. 퍼뮤테이션이 아무것도 안 바꾸는 흔한 경우라
         *          새로 만들지 않습니다 — 소유자가 패스라 이 항목은 놓을 것이 없습니다.
         */
        struct MaterialPSOEntry
        {
            RHIPipelineStateHandle _pso{ 0 };                      ///< 그릴 PSO(`_owned` 또는 패스 PSO)
            RHIPipelineState       _owned{};                       ///< 이 변형을 위해 만든 PSO. 패스 PSO 를 그대로 가리키면 비어 있다
            AsyncLoadState         _state{ AsyncLoadState::Idle }; ///< `Pending` 은 `beginMaterialPSO` 가 올린 뒤 만드는 중, `Failed` 는 오류를 한 번 남긴 뒤이고 다시 만들지 않는다. `Idle`(항목 없음)은 저장하지 않는다
            /// @brief `Failed` 면 만들지 못한 새 셰이더의 레이아웃입니다(컴파일이 졌거나 앞단에 닿지 못했으면 nullptr). 옛 변형으로 되돌려도 되는지 견준다
            const ShaderBindingLayout* _pFailedLayout{ nullptr };

            /** @brief 만드는 중인 항목입니다. */
            [[nodiscard]] static MaterialPSOEntry makeBuilding() { return MaterialPSOEntry{ 0, {}, AsyncLoadState::Pending }; }
            /** @brief 만든 항목입니다. @p pso 가 비면 만들지 못한 것이라 `makeFailed( nullptr )` 입니다. */
            [[nodiscard]] static MaterialPSOEntry ready( RHIPipelineState&& pso )
            {
                const RHIPipelineStateHandle handle = pso._handle;
                return handle != nullptr ? MaterialPSOEntry{ handle, std::move( pso ), AsyncLoadState::Ready } : makeFailed( nullptr );
            }
            /** @brief 패스 PSO 를 그대로 가리키는 항목입니다(소유하지 않는다). 0 이면 `makeFailed( nullptr )` 입니다. */
            [[nodiscard]] static MaterialPSOEntry makeFromPass( RHIPipelineStateHandle passPSO )
            {
                return passPSO != nullptr ? MaterialPSOEntry{ passPSO, {}, AsyncLoadState::Ready } : makeFailed( nullptr );
            }
            /** @brief 만들지 못한 항목입니다. 셰이더가 컴파일됐으면 그 레이아웃을 @p pNewLayout 으로 넘깁니다(빠뜨리지 않게 기본값이 없다). */
            [[nodiscard]] static MaterialPSOEntry makeFailed( const ShaderBindingLayout* pNewLayout ) { return MaterialPSOEntry{ 0, {}, AsyncLoadState::Failed, pNewLayout }; }
        };

        /**
         * @struct PassPSOEntry
         * @brief 엔진 패스 · 파이프라인 컴퓨트 패스의 PSO 하나와, 컴퓨트면 그 PSO 에서 풀어 둔 매개변수 표입니다(`ComputeShaderBindings::tryResolve` — 기록은 이름을 찾지 않는다).
         */
        struct PassPSOEntry
        {
            RHIPipelineState      _pso{};
            ComputeShaderBindings _computeBindings{};
        };

        RenderPSOCache();
        ~RenderPSOCache();

        RenderPSOCache( const RenderPSOCache& )            = delete;
        RenderPSOCache& operator=( const RenderPSOCache& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) 바인딩 레이아웃: PSO 를 만든 desc 로 리플렉션 레이아웃을 만들어 핸들에 연결한다
        // ------------------------------------------------------------------------------
        /**
         * @brief 레이아웃 캐시입니다(스레드 안전, 저장소가 소유). PSO 를 만들기 전에 작업 풀에서 레이아웃을 구하는 쪽(`PreparedGraphicsPSO::prepare`)이 쓴다.
         * @details 렌더 스레드에서 구하면 스테이지마다 리플렉션이 디스크를 읽어 프레임이 멈춘다. 구한 레이아웃은 `linkLayout` 으로 핸들에 잇는다.
         */
        ShaderBindingLayoutCache& getBindingLayoutCache();
        /** @brief 미리 구한 @p layout(같은 @p desc 로 레이아웃 캐시에서 구한 것)을 핸들에 잇습니다. 0 핸들은 무시합니다. desc 는 값으로 받아 보관한다. */
        void linkLayout( RHIPipelineStateHandle pso, const ShaderBindingLayout& layout, RHIPipelineStateDesc desc );
        /** @brief PSO 핸들의 바인딩 레이아웃입니다. 없으면 nullptr 입니다. */
        const ShaderBindingLayout* findLayout( RHIPipelineStateHandle pso ) const;
        /**
         * @brief PSO 를 만들 때 쓴 디스크립터를 돌려줍니다(셰이더 경로, define, 렌더 상태). 모르는 PSO 면 false 입니다.
         * @details 어떤 퍼뮤테이션이 실제로 걸렸는지 밖에서 볼 수 있는 유일한 방법입니다. 픽셀로는 안 보이는
         *          차이(알파 경로가 컴파일됐는가 같은)를 테스트가 여기서 확인합니다.
         */
        [[nodiscard]] bool tryGetDesc( RHIPipelineStateHandle pso, RHIPipelineStateDesc& outDesc ) const;
        /** @brief PSO 의 깊이 형식만 돌려줍니다(모르는 PSO · 깊이 없는 PSO 는 `Unknown`). 프레임마다 묻는 자리가 서술 전체(글 여럿)를 복사하지 않게 한다. */
        RHIFormat findDepthStencilFormat( RHIPipelineStateHandle pso ) const;
        /** @brief 두 PSO 의 정점 셰이더 파일이 같으면 true 입니다(모르는 PSO 는 false). */
        [[nodiscard]] bool hasSameVertexShader( RHIPipelineStateHandle first, RHIPipelineStateHandle second ) const;

        // ------------------------------------------------------------------------------
        // 2) 엔진 패스 PSO 와 출력 포맷별 PSO. Present 와 Canvas 처럼 주 출력에 그리는 패스는 대상 포맷마다 PSO 가 다르다
        // ------------------------------------------------------------------------------
        /**
         * @brief 패스 타입의 엔진 PSO 를 둡니다. 다른 핸들을 덮어쓰면 옛 핸들은 @p pDevice 로 해제한다(`IRHIDevice::releaseHandle` — 쓰던 프레임 뒤로 미룬다).
         * @param computeBindings 컴퓨트 PSO 면 그 PSO 에서 푼 매개변수 표입니다(그래픽스는 빈 값).
         */
        void setEnginePSO( IRHIDevice* pDevice, const hashed_string& passType, RHIPipelineState&& pso, const ComputeShaderBindings& computeBindings = ComputeShaderBindings{} );
        /** @brief 패스 타입의 엔진 PSO 입니다. 없으면 0 입니다. */
        RHIPipelineStateHandle findEnginePSO( const hashed_string& passType ) const;
        /** @brief 패스 타입의 엔진 컴퓨트 PSO 와 풀어 둔 매개변수 표입니다. 없으면 빈 값(`isValid` 거짓)입니다. */
        ComputePipeline findEngineComputePSO( const hashed_string& passType ) const;
        /** @brief 엔진 PSO 모두입니다. 머티리얼 변형을 만들 때 씬 메시 패스를 고르려고 훑습니다(기록 전). */
        const unordered_map<hashed_string, PassPSOEntry>& getEnginePSOs() const;
        /**
         * @brief 렌더 파이프라인 그래픽스 패스의 PSO 를 패스 이름으로 둡니다. 실패(0)도 기록합니다. 덮어쓴 옛 핸들은 `setEnginePSO` 와 같이 해제한다.
         * @details 같은 종류의 패스가 여럿(그림자 둘)이어도 패스마다 제 서술의 PSO 다 — 종류가 열쇠면 둘째 패스의 셰이더 · 상태가 조용히 버려진다(언리얼 RDG · 유니티 Render Graph 도 패스는 인스턴스 단위다).
         */
        void setPipelinePassPSO( IRHIDevice* pDevice, const hashed_string& passName, RHIPipelineState&& pso );
        /** @brief 그 패스의 PSO 가 등록돼 있으면 true 와 함께 반환합니다(값이 0 이어도 등록된 것입니다). */
        [[nodiscard]] bool tryGetPipelinePassPSO( const hashed_string& passName, RHIPipelineStateHandle& outPipelineState ) const;

        /** @brief 주 출력에 그리는 패스(Present, Canvas)의 대상 포맷별 PSO 를 둡니다. 실패(0)도 기록합니다. 부르는 쪽이 폴백으로 갑니다. 덮어쓴 옛 핸들은 `setEnginePSO` 와 같이 해제한다. */
        void setOutputPSO( IRHIDevice* pDevice, const hashed_string& passType, RHIFormat targetFormat, RHIPipelineState&& pso );
        /** @brief 그 패스와 대상 포맷의 PSO 가 등록돼 있으면 true 와 함께 반환합니다(값이 0 이어도 등록된 것입니다). */
        [[nodiscard]] bool tryGetOutputPSO( const hashed_string& passType, RHIFormat targetFormat, RHIPipelineStateHandle& outPipelineState ) const;

        /**
         * @brief 코드가 짓는 PSO(모듈 확장 프로그램 · 쿠키 아틀라스 · 층 굽기 · 디퍼드 타일 · 입자) 하나를 서술체 지문(`RHIPipelineStateDesc::computeHash`)으로 둡니다. 실패(0)도 기록합니다(만들기를 되풀이하지 않는다).
         * @details 부르는 쪽이 키를 고르지 않는다 — 서술 전체가 키라 포맷 · 상태를 키에서 빠뜨릴 수 없다. 머티리얼 변형 키 공간을 빌리지 않는다.
         */
        void setGlobalPSO( IRHIDevice* pDevice, uint64 descHash, RHIPipelineState&& pso );
        /**
         * @struct PSOLookup
         * @brief PSO 하나의 준비 상태와 그릴 핸들입니다. 상태와 핸들을 한 조회로 같이 준다 — 따로 물으면 조회가 둘이고 그 사이에 상태가 바뀔 수 있다.
         */
        struct PSOLookup
        {
            AsyncLoadState         _state{ AsyncLoadState::Idle }; ///< `Idle` 이면 처음 보는 키다(항목이 없다)
            RHIPipelineStateHandle _pso{ 0 };                      ///< `Ready` 면 그 PSO, `Failed` 면 0. 코드 PSO 는 `Idle` · `Pending` 이어도 핫 리로드가 맡아 둔 옛 PSO 가 있으면 그것이다

            /** @brief 만들기가 끝났으면(성공이든 실패든) true 입니다 — 다시 청해도 답이 그대로다. */
            [[nodiscard]] bool isFinished() const { return _state == AsyncLoadState::Ready || _state == AsyncLoadState::Failed; }
        };
        /**
         * @brief 그 지문의 코드 PSO 의 상태와 그릴 핸들입니다. 핫 리로드 뒤 새 PSO 가 설 때까지(`Idle` · `Pending`)는 맡아 둔 옛 PSO 를 준다 — 다시 만드는 동안 그 그림이 사라지지 않는다.
         */
        [[nodiscard]] PSOLookup findGlobalPSO( uint64 descHash ) const;
        /**
         * @brief 처음 보는 코드 PSO(`findGlobalPSO` 가 `Idle`) 하나의 생성을 빌더의 급한 줄에 넣고 `Pending` 으로 올립니다. 렌더 스레드만 부릅니다. 결과는 `pollMaterialPSOBuilds` 가 합친다.
         * @details 만드는 중에 핫 리로드가 빌더를 비워도 저장소가 다시 넣는다 — 셋업에서 한 번만 청한 PSO 도 `Pending` 에 남지 않는다.
         * @param pPurpose 실패 로그에 적을 쓰임입니다(문자열 리터럴 — 결과가 올 때까지 가리킨다).
         */
        void requestGlobalPSO( IRHIDevice* pDevice, const RHIPipelineStateDesc& desc, uint64 descHash, const utf8* pPurpose, TaskExecutionThread placement );
        /** @brief 렌더 파이프라인의 컴퓨트 패스 PSO 와 그 PSO 에서 푼 매개변수 표를 패스 이름으로 둡니다(XML 패스 하나에 PSO 하나). 실패(0)도 기록합니다. */
        void setPipelineComputePSO( IRHIDevice* pDevice, const hashed_string& passName, RHIPipelineState&& pso, const ComputeShaderBindings& computeBindings );
        /** @brief 그 컴퓨트 패스의 PSO 가 등록돼 있으면 true 와 함께 반환합니다(값이 0 이어도 등록된 것입니다). */
        [[nodiscard]] bool tryGetPipelineComputePSO( const hashed_string& passName, ComputePipeline& outPipeline ) const;

        /**
         * @brief 셰이더 핫 리로드가 맡아 둔 옛 PSO 를 그 칸에 되돌립니다(`invalidatePSOsUsingShader` 뒤에 새 PSO 를 만들지 못한 쪽이 부른다). 맡아 둔 것이 없으면 0 입니다. 아래 `restore*PSO` 다섯에 공통입니다.
         * @details 옛 PSO 는 새 PSO 를 만들었을 때만 놓는다 — 컴파일은 됐는데 PSO 생성(정점 입력 · 스테이지 연결 · GL 링크)에서 진 셰이더가 그 패스를 비우지 않는다.
         *          DiligentCore `ReloadablePipelineState::Reload` 가 새 파이프라인을 만들었을 때만 바꿔 끼우는 규칙을 빌렸다(코드는 옮기지 않았다, Apache-2.0).
         *          https://github.com/DiligentGraphics/DiligentCore/blob/master/Graphics/GraphicsTools/src/ReloadablePipelineState.cpp
         * @param pNewLayout 만들지 못한 새 셰이더의 레이아웃입니다(셰이더 컴파일이 졌으면 nullptr). 옛 PSO 와 머티리얼 데이터의 구조가 다르면 되돌리지 않고 0 입니다 —
         *                   머티리얼 버퍼는 이미 새 구조라 옛 PSO 가 틀린 값을 읽는다. 옛 PSO 는 맡아 둔 채라 구조를 되돌린 다음 리로드가 다시 쓸 수 있다.
         * @return 되돌린 PSO 입니다(옛 셰이더로 만든 것이라 다음 리로드가 다시 만들어 본다). 그 칸의 `set*` 가 유효한 PSO 를 받으면 맡아 둔 것은 그때 놓는다.
         */
        [[nodiscard]] RHIPipelineStateHandle restoreEnginePSO( const hashed_string& passType, const ShaderBindingLayout* pNewLayout );
        [[nodiscard]] RHIPipelineStateHandle restorePipelinePassPSO( const hashed_string& passName, const ShaderBindingLayout* pNewLayout );
        [[nodiscard]] RHIPipelineStateHandle restoreOutputPSO( const hashed_string& passType, RHIFormat targetFormat, const ShaderBindingLayout* pNewLayout );
        [[nodiscard]] RHIPipelineStateHandle restoreGlobalPSO( uint64 descHash, const ShaderBindingLayout* pNewLayout );
        [[nodiscard]] RHIPipelineStateHandle restorePipelineComputePSO( const hashed_string& passName, const ShaderBindingLayout* pNewLayout );

        /** @brief 셰이더 리로드 뒤 PSO 를 다시 만들지 못해 앞의 PSO 로 되돌렸다는 알림입니다. @p desc 는 만들지 못한 PSO 의 서술(받는 쪽은 스테이지마다의 셰이더 경로를 읽는다), @p label 은 패스 · 쓰임 이름이다. */
        using KeptPreviousDelegate = Delegate<void( const RHIPipelineStateDesc& desc, string_view label )>;
        /**
         * @brief 되돌림 알림을 겁니다. 어느 스레드에서나 걸고 놓으며, 알림은 되돌린 스레드(렌더 스레드)에서 온다.
         * @details 되돌린 사실은 오류 로그로도 남지만, 개발 도구의 셰이더 리로드 알림(`ShaderRecompiler::copyLastFailures`)은 로그를 읽지 않는다 — 컴파일 묶음이 끝난 뒤
         *          렌더 스레드에서 지는 PSO 생성을 그 알림에 싣는 자리다. 런타임은 개발 도구를 모르고 이 확장점만 낸다.
         */
        [[nodiscard]] Subscription subscribeKeptPrevious( KeptPreviousDelegate observer );
        /** @brief 되돌린 쪽(`FramePSOManager` 의 패스 · 코드 PSO, 변형 합치기)이 오류 로그와 함께 부릅니다. 구독이 없으면 아무 일도 하지 않습니다. */
        void notifyKeptPrevious( const RHIPipelineStateDesc& desc, string_view label );

        // ------------------------------------------------------------------------------
        // 3) 머티리얼 퍼뮤테이션 변형: 키는 `MaterialPSOKey`(패스 PSO, 퍼뮤테이션 해시, 뷰 모드, 정점 형식, 컬 반전)
        // ------------------------------------------------------------------------------
        /**
         * @brief 그 키가 처음이면 `Pending` 항목을 올리고 true 를 반환합니다. 이미 있으면(만드는 중이든 끝났든) 아무것도 하지 않고 false 입니다.
         * @details 만드는 쪽이 "내가 만든다" 를 한 번에 정하는 자리다 — `hasMaterialPSO` 로 묻고 `setMaterialPSO` 로 넣는 두 걸음은 만드는 스레드가 둘이 되면 같은 키를 두 번 만든다.
         *          true 를 받은 쪽은 `setMaterialPSO( pDevice, key, ready/failed )` 로 끝낸다.
         */
        [[nodiscard]] bool beginMaterialPSO( const MaterialPSOKey& key );
        /**
         * @brief 변형을 둡니다(있으면 덮어씁니다). `Absent` 항목은 둘 수 없습니다(assert) — 만드는 중이면 `makeBuilding()`, 끝났으면 `ready` · `makeFailed` 를 넘깁니다.
         * @details 셰이더 핫 리로드가 그 키의 옛 변형을 맡아 두었으면(`invalidatePSOsUsingShader`), `Failed` 는 옛 변형을 되돌려 두고(`_pFailedLayout` 과 머티리얼 데이터의 구조가 다르면 되돌리지 않고 `Failed` 를 둔다) `Ready` 는 옛 변형을 @p pDevice 로 놓는다.
         * @return 그 키에 둔 상태입니다. `makeFailed` 를 넘겼는데 `Ready` 면 옛 변형으로 계속 그린다.
         */
        AsyncLoadState setMaterialPSO( IRHIDevice* pDevice, const MaterialPSOKey& key, MaterialPSOEntry&& entry );
        /**
         * @brief 그 키의 준비 상태와 변형 PSO 입니다. 항목이 없으면 `_state` 가 `Idle` 입니다.
         * @details `_pso` 는 `Ready` 일 때만 값이 있고 그 밖(없음 · 만드는 중 · 실패)은 0 이며, 부르는 쪽은 그 배치를 그리지 않습니다(패스 PSO 로 바꿔 그리면 머티리얼 · 보기 모드가 다른 그림이 된다).
         *          0 이 "없음", "만드는 중", "실패" 중 무엇인지는 `_state` 가 답합니다(`Pending` 이면 `RT.PSO.pendingBatches` 로 센다). 배치 표가 칸마다 부르므로 한 잠금 · 한 조회다.
         */
        [[nodiscard]] PSOLookup findMaterialPSO( const MaterialPSOKey& key ) const;
        /**
         * @brief 변형 표나 레이아웃 표가 바뀔 때마다 오르는 변경 번호입니다(`beginMaterialPSO` · `setMaterialPSO` · `linkLayout` · 해제 · 비우기).
         * @details 같으면 `findMaterialPSO` · `findLayout` 의 답이 그대로라, 배치 PSO 표가 조회를 되풀이하지 않는다(언리얼 PSO 캐시가 변경 때만 갱신하는 자리).
         */
        [[nodiscard]] uint64 getGeneration() const;
        /**
         * @brief `Pending` 키 하나의 생성을 빌더 줄에 넣습니다(`beginMaterialPSO` 가 true 를 준 쪽이 부릅니다). 렌더 스레드만 부릅니다.
         * @param priority 이번 프레임 배치가 필요한 키면 `High`, 미리 만들기면 `Low` 입니다.
         * @param placement `Worker` 면 빌더 스레드가, `CallingThread` 면 `pollMaterialPSOBuilds` 를 부른 스레드가 만듭니다.
         */
        void requestMaterialPSO( IRHIDevice* pDevice, const MaterialPSOKey& key, RHIPipelineStateDesc&& desc, Priority priority, TaskExecutionThread placement );
        /**
         * @brief 빌더가 끝낸 결과(머티리얼 변형 · 코드 PSO)를 캐시에 합칩니다(`Pending` → `Ready` · `Failed`, 레이아웃 등록 포함). 렌더 스레드가 셋업 구간(기록 전)에만 부릅니다.
         * @details 저장소는 렌더러(주 화면 · 미리보기)가 함께 쓰고 렌더러마다 부른다 — 예산은 장치 프레임에 하나라 부른 횟수만큼 늘지 않는다(`IRHIDevice::getFrameNumber`).
         *          합치면 핫 리로드가 맡아 둔 옛 PSO 를 놓는다 — 이번 프레임이 받은 핸들이 죽지 않게, 핸들을 처음 청하기 전(프레임 첫머리)에 부른다.
         * @param placement `CallingThread` 면 먼저 앞단이 선 작업을 이 프레임에 남은 예산(@p budgetMicroseconds — 0 이거나 결정적 실행이면 전부, `FrameTimeBudget`) 안에서 이 스레드가 만듭니다.
         * @return 이번에 `Ready` 로 합친 항목 수입니다. 저장소를 함께 쓰는 다른 렌더러의 호출이 먼저 합쳤으면 0 일 수 있다.
         */
        uint32 pollMaterialPSOBuilds( IRHIDevice* pDevice, TaskExecutionThread placement, uint32 budgetMicroseconds );

        // ------------------------------------------------------------------------------
        // 4) 수명
        // ------------------------------------------------------------------------------
        /** @brief 빌더 스레드를 합류하고 모두 파괴합니다(`releasePSOs`). 디바이스를 놓기 전에 부릅니다 — 만드는 중인 PSO 하나를 기다리므로 프레임 안에서 부르지 않는다. */
        void releaseAll( IRHIDevice* pDevice );
        /**
         * @brief 저장소의 PSO 를 모두 파괴하고 비웁니다. 디바이스가 살아 있을 때 부릅니다. 빌더 스레드는 기다리지 않습니다 — 만드는 중이던 것은 끝나면 버린다(파이프라인 바꾸기).
         * @details 순서가 규칙입니다: 머티리얼 변형(소유한 것만) → 엔진 · 파이프라인 패스 PSO → 출력 포맷별 PSO → 레이아웃 테이블.
         *          `_owned` 가 빈 변형은 패스 PSO 를 그대로 가리킬 뿐이라 놓을 것이 없습니다. 레이아웃 캐시가 내준 레이아웃은 그대로다(미리 지은 앞단이 가리킨다).
         */
        void releasePSOs( IRHIDevice* pDevice );
        /**
         * @brief 셰이더 핫 리로드: 그 셰이더로 만든 PSO 만 칸에서 빼 맡아 둡니다(레이아웃 캐시는 그 셰이더 것만 버린다). 빈 자리는 `FramePSOManager::createPassPSOs` · 지연 생성이 다시 채웁니다.
         * @details 언리얼 셰이더 핫 리로드처럼 바뀐 셰이더를 쓰는 PSO 만 다시 만든다 — 패스 자원(상수 버퍼 · 풀 · 그리기 캐시)은 그대로다.
         *          맡아 둔 PSO 는 같은 칸에 새 PSO 가 들어올 때 놓고, 새 PSO 를 만들지 못하면 되돌린다(`restore*PSO` · `setMaterialPSO`). 다시 만들지 않는 칸의 것은 `releaseAll` 이 놓는다.
         *          머티리얼 변형은 제 셰이더가 바뀌었거나 제 패스 PSO 를 뺀 것만 맡는다(변형 키에 패스 PSO 핸들이 들어 있다). 패스 PSO 가 새것으로 바뀌면 그 위에 맡아 둔 변형은 새 핸들의 키로 옮긴다 — 뒤에 변형 생성이 져도 되돌릴 것이 남는다.
         *          `Failed` 변형과 실패(0)로 적힌 모듈 프로그램은 지운다 — 고친 셰이더로 다시 만들어 본다.
         *          만드는 중(`Pending`)인 변형도 지우고 빌더의 작업을 무효로 한다(`MaterialPSOBuilder::discardPending`) — 옛 바이트코드로 만든 PSO 를 받지 않는다. 만드는 중인 코드 PSO 는 새로 넣는다.
         * @return 칸에서 뺀 PSO 수입니다(패스 PSO 를 그대로 가리키는 변형은 세지 않는다).
         */
        uint32 invalidatePSOsUsingShader( string_view shaderPath );
        /**
         * @brief 머티리얼 변형을 모두 파괴하고 비웁니다. 만드는 중인 변형은 빌더 작업까지 무효로 합니다. 엔진 · 패스 · 출력 PSO 는 그대로이고, 다음 셋업이 쓰는 변형만 다시 만듭니다.
         * @return 파괴한 PSO 수입니다.
         */
        uint32 releaseMaterialPSOs( IRHIDevice* pDevice );

    private:
        /** @brief 그 키의 항목이 어떤 상태로든(`Pending` · `Ready` · `Failed`) 이미 있는지 반환합니다. */
        bool hasMaterialPSO( const MaterialPSOKey& key ) const;
        /** @brief 디바이스가 이미 사라졌을 때 부릅니다. 핸들만 잊습니다. */
        void clearAll();
        /** @brief 레이아웃 없이 desc 만 핸들에 적습니다 — 어느 셰이더로 만들었는지 `invalidatePSOsUsingShader` 가 알게 한다(레이아웃이 필요 없는 테스트 장치). 0 핸들은 무시합니다. */
        FUNCTION( TestCallable )
        void registerDesc( RHIPipelineStateHandle pso, const RHIPipelineStateDesc& desc );
        /** @brief 빌더 줄에 있거나 만드는 중인 작업 수입니다(계측). */
        [[nodiscard]] FUNCTION( TestCallable )
        uint32 getPendingMaterialPSOBuilds() const;

    private:
        struct Impl;
        unique_ptr<Impl> _impl; ///< 저장소 표 · 잠금 · 레이아웃 캐시 · 변형 빌더(이 파일만 안다 — 언리얼 `TPimplPtr`). 데이터만 숨기고 공개 함수 몸통은 바깥 클래스에 한 번 적는다
    };

    /**
     * @struct GPUMeshBatchPSO
     * @brief 메시 배치를 그릴 PSO 하나와 그 바인딩 레이아웃 · 만들기 상태입니다(같은 변형 조건의 배치가 나눠 쓴다).
     */
    struct GPUMeshBatchPSO
    {
        RHIPipelineStateHandle     _pso{ 0 };           ///< 그릴 PSO — 0 이면(만드는 중 · 실패 · 없음) 그 배치는 그리지 않는다. `_state` 가 `Pending` 인데 0 이 아니면 직전 변형이나 기본 변형이다
        const ShaderBindingLayout* _pLayout{ nullptr }; ///< `_pso` 의 바인딩 레이아웃
        AsyncLoadState             _state{ AsyncLoadState::Idle };
        /// @brief `Pending` 인데 기본 변형(`GPUShaderPermutation::_basePermutation`)으로 대신 그리면 1 입니다. 캡처는 이 묶음도 기다린다(`FrameDrawCounters::getPendingPSOBatchCount`) — 대신 그린 그림이 사진에 들지 않게.
        uint8 _bBaseFallback{ SW_FALSE };
        /// @brief 패스 셰이더로 깊이만 그려 정점에서 위치만 쓰면 1 입니다 — 깊이 전용 인덱스(`GPUMeshBatchBinding::_depthIndexBuffer`)로 그린다. 머티리얼 셰이더 깊이(컷오프 · 정점 변형 · 변위)는 UV · 노멀을 읽어 0 이다.
        uint8 _bPositionOnly{ SW_FALSE };
    };
} // namespace sw
