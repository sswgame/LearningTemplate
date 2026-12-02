/**
 * @file Engine/VFX/SceneVFXProviderSubsystem.h
 * @brief VFX 의 렌더 기여입니다(씬 서브시스템) — 파티클 라이트와 방출기마다의 입자 그리기를 렌더러에 냅니다. 렌더러는 `VFXComponent` 를 모릅니다.
 * @details 언리얼 나이아가라가 시스템 프록시로 렌더러에 내는 자리와 같습니다(기억). 입자 형식 자체(`VFXParticle.h`)는 렌더러의 VFX 절반(`Renderer/VFX`)과 함께 읽습니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/GameObject/Registry/PrimitiveComponent.h"
#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/VFX/GPUParticle.h"

namespace sw
{
    class GameObjectManager;
    class MeshInstanceBatch;

    /** @brief 입자 그리기 하나의 공통 값입니다. */
    struct SceneParticleBatchDesc
    {
        float4x4      _world{};                       ///< 입자를 월드로 옮기는 행렬(행벡터 규약, `VFXComponent::getEmitterWorldMatrix`)
        float3        _sortPosition{};                ///< 투명 정렬의 깊이를 재는 방출기 자리(월드) — 월드 공간 입자의 행렬은 방출기 자리가 아니다
        hashed_string _texturePath{};                 ///< 입자 텍스처(에셋 id)
        uint8         _bAdditive{ SW_FALSE };         ///< 더하기 블렌드면 SW_TRUE
        uint8         _bRibbon{ SW_FALSE };           ///< 띠면 SW_TRUE
        VFXSortMode   _sortMode{ VFXSortMode::None }; ///< 방출기 안 입자의 그리는 순서(`VFXEmitterDef::_sortMode`)
        VFXSpriteDef  _sprite{};                      ///< 빌보드 정렬 · 플립북 · 소프트 파티클(`VFXEmitterDef::_sprite`)
        /// @brief 효과의 패스 · 레이어 값(`VFXComponent::getRenderFlags`)입니다. 입자는 투명 패스에서만 그려 그림자 칸은 읽히지 않는다(언리얼 반투명 입자도 기본은 그림자를 드리우지 않는다).
        PrimitiveRenderFlags _renderFlags{};
    };

    /** @class ISceneParticleSink @brief 입자 그리기를 받는 쪽입니다(렌더러의 `GPUSceneBuilder`). 낸 순서가 정렬 전 후보 순서입니다. */
    class ISceneParticleSink
    {
    public:
        virtual ~ISceneParticleSink() = default;

        /** @brief CPU 로 시뮬레이션한 입자 배열 하나를 싣습니다. 배열은 공유합니다(방출기가 단계마다 새 배열을 낸다). */
        virtual void addCPUParticles( const shared_ptr<const vector<GPUParticle>>& pListParticle, const SceneParticleBatchDesc& desc ) = 0;
        /** @brief GPU 로 시뮬레이션하는 방출기의 요청 하나를 싣습니다. */
        virtual void addGPUParticles( const VFXGPUEmitterRequest& request, const SceneParticleBatchDesc& desc ) = 0;
        /** @brief GPU 메시 방출기 하나를 싣습니다 — 인스턴스 칸은 받는 쪽이 찾습니다. */
        virtual void addGPUMeshEmitter( const VFXGPUEmitterRequest& request, const MeshInstanceBatch& batch, const float4x4& world, float32 meshRadius ) = 0;
    };

    /** @class SceneVFXProviderSubsystem @brief 씬의 `VFXComponent` 를 렌더러에 내는 씬 서브시스템입니다. */
    class SceneVFXProviderSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: VFX 는 그리기 전용이다.
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        static constexpr const utf8*             kSubsystemName = "SceneVFXProviderSubsystem";
        const utf8*                              getSubsystemName() const override { return kSubsystemName; }

        explicit SceneVFXProviderSubsystem( GameObjectManager& manager );

        void update( float32 deltaTime ) override { (void)deltaTime; }
        void onSceneCleared() override {}
        void contributeLights( SceneLightPhase phase, vector<GPULight>& inoutList ) const override;
        void contributeParticles( ISceneParticleSink& sink ) const override;

    private:
        const GameObjectManager& _manager;
    };
} // namespace sw
