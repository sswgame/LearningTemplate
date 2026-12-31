/**
 * @file SceneRHISubsystem.h
 * @brief 기동 순서에서 SceneRHI 를 맡는 서브시스템입니다. 씬 매니저에 디바이스를 연결합니다. 렌더러 쪽 서브시스템 가운데 종료가 가장 먼저라 씬에서 디바이스를 먼저 뗍니다.
 * @details 백엔드 교체 뒤 다시 시작하며 새 디바이스를 연결합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/World/Scene/ISceneRenderBinding.h"

namespace sw
{
    class IRHIDevice;
    class Mesh;
    class RHISubsystem;

    /**
     * @class SceneRHISubsystem
     * @brief 씬의 디바이스를 연결하는 서브시스템입니다.
     */
    class SW_API SceneRHISubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 항목이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "SceneRHI", MemoryTag::RenderCPU );
        SW_SUBSYSTEM_SLOT( SceneRHISubsystem, Optional, ScopeOnly );

        /** @brief @p rhiSubsystem 은 이것보다 오래 삽니다(이것이 그것에 의존합니다). */
        explicit SceneRHISubsystem( const RHISubsystem& rhiSubsystem );

        SubsystemInitResult                initializeSubsystem() override;
        void                               shutdownSubsystem() override;
        span<const utf8* const>            getSubsystemDependencies() const override;
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient; ///< 전용 서버는 만들지 않는다(등록 줄이 읽는다)

        /**
         * @brief GPU 자원을 가진 에셋 캐시(텍스처 · 머티리얼 · 메시)에 올릴 디바이스를 붙이거나(nullptr 면) 뗍니다.
         * @details 기동 · 종료가 부르고, 백엔드 교체는 자원 다시 올리기(`RHIRenderResource::initAllForDevice`) 앞에서 부른다 — 머티리얼을 다시 올리면
         *          텍스처를 요청하는데 이 단계는 그 뒤(`restartStopped`)에야 다시 선다. 붙지 않은 캐시는 요청을 실패시킨다(텍스처 머티리얼이 체커가 된다).
         */
        static void linkAssetCaches( IRHIDevice* pDevice );

    private:
        /**
         * @class SceneRenderBinding
         * @brief 씬 매니저가 맡기는 렌더 쪽 일(`ISceneRenderBinding`)입니다. 서브시스템이 그 인터페이스를 상속하지 않고 이 멤버를 씬 매니저에 건다(수명은 서브시스템과 같다).
         */
        class SceneRenderBinding final : public ISceneRenderBinding
        {
        public:
            /** @brief 씬 매니저에 걸기 전에 붙이고 뗀 뒤에 놓는다. 걸려 있는 동안 @p pDevice 는 nullptr 가 아니다. */
            void linkDevice( IRHIDevice* pDevice ) { _pDevice = pDevice; }

            void               flushRenderThread() override;
            [[nodiscard]] bool applySceneDefaults( Scene& scene, SceneDefaultsProgress& progress, const FrameTimeBudget& budget ) override;

        private:
            IRHIDevice* _pDevice{ nullptr };
        };

    private:
        const RHISubsystem&      _rhiSubsystem;
        SceneRenderBinding       _renderBinding;
        vector<shared_ptr<Mesh>> _listBuiltinMesh; ///< 장치가 붙어 있는 동안 쥐는 내장 도형 전부다. 로드 태스크가 채우고, 종료가 그 태스크를 기다린 뒤에만 만진다
    };
} // namespace sw
