/**
 * @file VFXComponent.h
 * @brief 파티클 효과(`*.vfx.xml`) 하나를 씬에서 재생하는 컴포넌트입니다(유니티 ParticleSystem, 언리얼 UNiagaraComponent 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/Queue/SharedVectorPool.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/VFX/GPUParticle.h"
#include "Engine/Rendering/VFX/VFXCPUSimulation.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/VFX/VFXGPUEmitter.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <variant>

namespace sw
{
    struct AnimatedValue;
    struct VFXEffectDef;
    struct GPULight;

    class CachedMaterialInstance;
    class GameObjectManager;
    class MeshInstanceBatch;
    class PrimitiveRegistry;

    /**
     * @class VFXMeshSlotVisibility
     * @brief 지난번 보인 칸을 들고, 이번 칸 목록과 다른 칸만 숨기거나 보입니다. 배치의 나머지 칸은 숨긴 채 둡니다.
     * @details 칸은 입자가 수명 내내 쥐는 인스턴스 칸이다(`VFXCPUSimulation::writeInstanceSlots`). 죽은 칸은 후보에서 빠지고(`MeshInstanceBatch::setEntryVisible`)
     *          살아 있는 칸만 그려진다 — 그리는 수가 살아 있는 수다(언리얼 Niagara 메시 렌더러의 인스턴스 수, 유니티 VFX Graph 의 alive list).
     *          숨김 토글은 그 칸 하나의 일이라 빌더가 부분 수집으로 그 칸만 고친다(불투명은 배치 구성원만, `GPUSceneBuilder::patchBatchMembership`).
     *          한 번에 드는 일은 지난번 · 이번 칸 수에 비례한다(배치 크기와 무관).
     */
    REFLECT( DevReflect )
    class SW_API VFXMeshSlotVisibility
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief @p batch 의 칸을 모두 숨기고 표를 비웁니다. 배치를 새로 만든 뒤 등록 전에 부릅니다. */
        void reset( MeshInstanceBatch& batch );
        /**
         * @brief 보일 칸을 @p listSlot 으로 바꿉니다 — 지난번 보였고 이번에 없는 칸은 숨기고, 이번 칸은 보입니다. 칸은 배치 항목 수보다 작고 서로 달라야 합니다.
         * @details 값(행렬 · 바운드 · 색)은 부르는 쪽이 이번 칸마다 쓴다.
         */
        void update( MeshInstanceBatch& batch, const vector<uint32>& listSlot );

    private:
        PROPERTY( NoSave )
        vector<uint32> _listVisibleSlot; ///< 지난번 보인 칸
        vector<uint8>  _listSlotMark;    ///< 칸마다 이번에 보이면 1(배치 항목 수 길이, 지난 · 이번 칸만 고쳐 쓴다)
    };

    /**
     * @class VFXComponent
     * @brief 효과의 방출기마다 시뮬레이션 하나를 돌립니다. CPU 방출기(`VFXCPUSimulation`)는 틱마다 살아 있는 입자(`GPUParticle`)를 새 배열로 내고,
     *        GPU 방출기(`VFXGPUEmitter`)는 누적 단계 수의 요청(`VFXGPUEmitterRequest`)을 내며 입자는 렌더 스레드의 컴퓨트가 만든다.
     * @details 방출기마다 시뮬레이션 대상(`ProcessorType`)을 효과를 읽을 때 정한다(언리얼 Niagara 의 방출기별 Sim Target). 대상은 모듈이 허락한
     *          곳(`VFXEmitterDef::computeSupportedTargets` — 물리 충돌은 CPU, 깊이 충돌은 GPU)이고, 둘 다 되면 GPU 다.
     *          GPU 메시 방출기는 인스턴스 배치를 `ProcessorType::GPU` 로 만들고 항목을 쓰지 않는다 — 컴퓨트가 인스턴스 칸에 쓴다(불투명 머티리얼만).
     *          렌더러는 씬의 컴포넌트 목록(`ComponentRegistry`)에서 이 컴포넌트를 찾아 빌보드 · 띠 방출기마다 투명 그리기 하나를 만든다(`GPUSceneBuilder::populateParticleBatches`).
     *          낸 배열은 고쳐 쓰지 않는다 — 렌더 스레드가 몇 프레임 뒤까지 읽으므로 다음 틱은 새 배열을 만든다.
     *
     *          메시 방출기(`VFXRenderMode::Mesh`)는 풀 크기만큼 항목을 가진 메시 인스턴스 배치(`MeshInstanceBatch`)를 프리미티브 레지스트리에 올리고
     *          틱마다 항목 행렬을 고친다 — 메시 경로(머티리얼 · 그림자 · 컬링 · 투명 정렬)를 그대로 탄다(언리얼 Niagara 메시 렌더러가 메시 드로우를 내는 것과 같다).
     *          CPU 메시 방출기의 항목은 입자가 수명 내내 쥐는 인스턴스 칸이다(`VFXCPUSimulation` 의 빈 칸 목록 — Niagara 의 free ID, VFX Graph 의 dead list).
     *          살아 있는 칸만 보이고 죽은 칸은 숨긴다(`VFXMeshSlotVisibility`) — 그리는 수가 살아 있는 수이고, 토글은 그 칸 하나라 빌더가 부분 수집으로 그 칸만 고친다.
     *          GPU 메시 방출기는 같은 모양을 GPU 가 한다 — 입자가 빈 칸 스택(dead list)에서 칸을 꺼내고 죽으면 돌려주며, 빈 칸은 컬링이 빼는 플래그를 켜(vfx_mesh_instance.hlsl)
     *          간접 인자의 인스턴스 수가 살아 있는 수다. CPU 는 그 수를 모른다.
     *          충돌은 물리 씬(3D)을 시뮬레이션 공간으로 감싼 질의(`IVFXCollisionScene`)로 묻는다. 파티클 라이트는 `appendGPULights` 가 씬 라이트 목록에 붙인다.
     *
     *          효과는 `_effectPath` 를 읽을 때(상태 로드 · 프로퍼티 변경 · `setEffectPath`) 다시 만든다. 읽지 못하면 방출기가 없고 아무것도 그리지 않는다(효과 데이터가 오류를 남긴다).
     *          방출기 씨앗은 `_seed` 와 방출기 번호로 정해진다(같은 씨앗이면 같은 입자 — `VFXCPUSimulation`). 플레이를 시작하면 `_bPlayOnBegin` 일 때 재생하고,
     *          플레이 밖(에디터 미리보기 창)에서는 부르는 쪽이 `play` 를 부른다.
     *          효과 정의는 공유 에셋 캐시(`SW_SHARED_ASSET_CACHE( VFXEffectDef … )`)의 한 벌을 나눠 쥔다 — 같은 효과를 여럿 스폰해도 파일은 한 번 읽는다(Niagara 시스템 에셋과 같다).
     */
    REFLECT( Category = "Effects", DisplayName = "VFX", Tooltip = "Plays a particle effect (.vfx.xml); billboard and ribbon emitters draw as one transparent batch each, mesh emitters as mesh instances" )
    class SW_API VFXComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( VFXComponent );

        explicit VFXComponent( GameObject& owner );
        ~VFXComponent() override;

        /** @brief 월드 공간 입자의 기준 틀을 옮깁니다 — 원점 이동을 방출기의 움직임으로 읽어 입자를 밀지 않게. */
        void onWorldOriginShifted( const float3& delta ) override;
        /** @brief `_bPlayOnBegin` 이면 재생을 시작합니다. */
        void onBeginPlay() override;
        /** @brief 재생 중이면 시뮬레이션을 프레임 시간만큼 돌리고 입자를 냅니다. 방출이 끝나고 입자가 모두 사라지면 재생을 멈춥니다. */
        void onTick( TickContext& context ) override;
        /** @brief 읽어 들인 `_effectPath` 로 효과를 다시 만듭니다. */
        void onPostLoad() override;
        /** @brief `_effectPath` · `_seed` 가 바뀌면 효과를 다시 만들고, `_listUserParameter` 가 바뀌면 값만 다시 풉니다. */
        void onPropertyChanged( PropertyName propertyName ) override;

        /** @brief 처음부터 다시 재생합니다(입자를 지우고 방출기 시간을 0 으로). 효과가 없으면 재생하지 않습니다. */
        FUNCTION( Category = "Playback", DisplayName = "Play", CallInEditor )
        void play();
        /** @brief 재생을 멈추고 입자를 지웁니다. */
        FUNCTION( Category = "Playback", DisplayName = "Stop", CallInEditor )
        void stop();

        /** @brief 효과 파일을 바꾸고 바로 읽습니다. 재생은 멈춥니다. */
        void setEffectPath( string_view path );
        /** @brief 파일이 아닌 효과 @p pEffect 를 겁니다(언리얼 `UNiagaraComponent::SetAsset` 자리 — 코드 · 에디터가 지은 효과). 효과 파일 칸은 비고 재생은 멈춥니다. nullptr 이면 효과를 뗍니다. */
        void setEffect( shared_ptr<const VFXEffectDef> pEffect );
        /**
         * @brief 사용자 파라미터(`VFXUserParameterDef`)의 값을 덮습니다. 재생은 끊기지 않고 살아 있는 입자까지 따릅니다(언리얼 `UNiagaraComponent::SetVariable` 자리).
         * @return 효과에 없는 이름이면 오류를 남기고 false 이고 값을 남기지 않습니다.
         */
        bool setUserParameter( string_view name, const float4& value );
        /** @brief `parameter.<이름>` 은 사용자 파라미터(성분 4)입니다(덮어쓰지 않던 값은 `_bUnset`). 그 밖은 리플렉션 경로입니다. */
        [[nodiscard]] bool readAnimatedValue( string_view path, AnimatedValue& outValue ) const override;
        bool               writeAnimatedValue( string_view path, const AnimatedValue& value ) override;
        /** @brief 재생 중이면 true 입니다. */
        bool isPlaying() const { return _bPlaying; }
        /**
         * @brief 방출기 @p emitterIndex 를 켜고 끕니다(언리얼 Niagara `SetEmitterEnable`). 꺼진 방출기는 시간이 흐르지 않고 입자를 내지 않는다 — CPU 방출기는 다시 켜면 멈춘 자리부터, GPU 방출기는 렌더 스레드가 버퍼를 놓았으므로 새로 낸다.
         * @details 효과를 다시 읽으면(`setEffectPath` · 핫 리로드) 모두 켜진다. 에디터 미리보기의 방출기 격리(solo)도 이 길이다. 범위 밖이면 false 입니다.
         */
        bool setEmitterEnabled( uint32 emitterIndex, bool bEnabled );
        /** @brief 방출기 @p emitterIndex 가 켜져 있으면 true 입니다. 범위 밖이면 false 입니다. */
        bool isEmitterEnabled( uint32 emitterIndex ) const;

        /** @brief 효과의 방출기 수입니다. 효과를 읽지 못했으면 0 입니다. */
        uint32 getEmitterCount() const { return static_cast<uint32>( _listEmitter.size() ); }
        /** @brief 방출기 @p emitterIndex 의 데이터입니다. 번호는 `getEmitterCount` 보다 작아야 합니다. */
        const VFXEmitterDef& getEmitterDef( uint32 emitterIndex ) const;
        /** @brief 방출기 @p emitterIndex 의 텍스처 경로입니다. 효과를 읽을 때 한 번 intern 한다(수집이 방출기마다 프레임마다 묻는다). */
        const hashed_string& getEmitterTexturePath( uint32 emitterIndex ) const { return _listEmitter[emitterIndex].getTexturePath(); }
        /** @brief 방출기 @p emitterIndex 를 시뮬레이션하는 곳입니다(효과를 읽을 때 정했다). 번호는 `getEmitterCount` 보다 작아야 합니다. */
        ProcessorType getEmitterSimulationTarget( uint32 emitterIndex ) const;
        /**
         * @brief CPU 방출기 @p emitterIndex 가 마지막 틱에 낸 입자입니다. 입자가 없거나 GPU 방출기면 nullptr 입니다. 번호는 `getEmitterCount` 보다 작아야 합니다.
         */
        const shared_ptr<const vector<GPUParticle>>& getEmitterParticles( uint32 emitterIndex ) const;
        /** @brief 방출기 @p emitterIndex 의 입자(시뮬레이션 공간)를 월드로 옮기는 행렬입니다 — 로컬 공간은 컴포넌트의 행렬, 월드 공간은 재생 시작에 정한 기준 틀이다. 번호는 `getEmitterCount` 보다 작아야 합니다. */
        float4x4 getEmitterWorldMatrix( uint32 emitterIndex ) const;
        /** @brief GPU 방출기 @p emitterIndex 의 이번 요청입니다. 재생 중이 아니거나 CPU 방출기면 nullptr 입니다. 번호는 `getEmitterCount` 보다 작아야 합니다. */
        const VFXGPUEmitterRequest* findEmitterGPURequest( uint32 emitterIndex ) const;
        /** @brief CPU 방출기들의 살아 있는 입자 수입니다. GPU 방출기의 입자는 GPU 버퍼에만 있어 세지 않습니다. */
        uint32 getCPUAliveParticleCount() const;
        /** @brief 모든 방출기가 이번 재생에서 번호를 쓴 입자 수(풀이 차서 버린 입자 포함)입니다. 생성 일정에서 오므로 CPU · GPU 방출기가 같다. */
        uint64 getSpawnedParticleCount() const;
        /** @brief 메시 방출기 @p emitterIndex 의 인스턴스 배치입니다. 메시 방출기가 아니거나 등록 전 · 메시를 잡지 못했으면 nullptr 입니다. */
        const MeshInstanceBatch* findEmitterMeshBatch( uint32 emitterIndex ) const;
        /** @brief 메시 방출기 @p emitterIndex 의 메시 반지름(원점에서 가장 먼 바운드 모서리, 크기 1 기준)입니다. 배치가 없으면 0 입니다. */
        float32 getEmitterMeshRadius( uint32 emitterIndex ) const;
        /** @brief 모든 방출기(빌보드 · 띠 · 메시, CPU · GPU)의 패스 · 레이어 값입니다. */
        const PrimitiveRenderFlags& getRenderFlags() const { return _renderFlags; }

        /**
         * @brief 파티클 라이트(`VFXLightDef`)를 @p outList 끝에 점광으로 붙입니다(마지막 틱에 낸 입자로). 꺼져 있거나 입자가 없으면 붙이지 않습니다.
         * @details 씬 라이트 수집(`GPULightBuffer::collectSceneLights`)이 라이트 컴포넌트 뒤에 부른다. 방출기마다 낸 순서의 앞 `_maxLights` 개다.
         */
        void appendGPULights( vector<GPULight>& outList ) const;

    protected:
        /** @brief 씬의 효과 목록(`ComponentRegistry`)에 등록합니다. 렌더러가 씬 전체를 훑지 않고 이 목록을 봅니다. */
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /**
         * @class Emitter
         * @brief 방출기 하나입니다 — 시뮬레이션(CPU 나 GPU), 켜짐, 이번 틱에 낸 입자나 요청, 메시 방출기의 메시와 인스턴스 배치를 함께 듭니다.
         * @details CPU · GPU 갈래는 이 형식 안에서만 가른다. 재생 상태 · 레지스트리 등록은 컴포넌트가 정해 인자로 넘긴다.
         *          월드 행렬은 CPU 갈래만 쓰므로 컴포넌트를 넘겨받아 그 갈래 안에서 얻는다(GPU 는 요청을 그리는 쪽이 따로 읽는다).
         */
        class Emitter
        {
        public:
            /** @brief @p pDef 가 허락하는 대상(`VFXEmitterDef::computeSupportedTargets`)의 시뮬레이션을 만듭니다. 켜진 채로 시작합니다. */
            Emitter( shared_ptr<const VFXEmitterDef> pDef, uint64 seed, float32 spawnScale );

            /** @brief 시뮬레이션만 생성 배율 @p spawnScale 로 새로 만듭니다. 켜짐과 메시 배치는 그대로이고 사용자 값은 다시 넘겨야 합니다. */
            void rebuildSimulation( float32 spawnScale );
            /** @brief 시뮬레이션을 처음으로 되돌립니다(GPU 방출기는 새 재생 번호를 받는다). */
            void restart();
            /** @brief 프레임 시간만큼 나아갑니다. GPU 방출기는 @p pCollision 을 보지 않습니다. */
            void update( float32 deltaSeconds, const IVFXCollisionScene* pCollision );
            /** @brief 되감을 시간만큼 앞 단계로 돌아갑니다. GPU 방출기는 @p pCollision 을 보지 않습니다. */
            void rewind( Duration rewound, const IVFXCollisionScene* pCollision );
            /** @brief 이번 틱의 결과를 냅니다 — CPU 는 살아 있는 입자를 새 배열로(없거나 꺼졌으면 nullptr), GPU 는 재생 중이고 켜졌을 때 요청을 냅니다. */
            void publish( bool bPlaying );

            void setUserValues( const VFXEmitterUserValues& values );
            void setEmitterTransform( const float4x4& emitterToSimulation );
            /** @brief 바람 · 힘장(월드)을 넘깁니다. CPU 는 @p component 에서 시뮬레이션 → 월드 행렬도 얻습니다. */
            void setForceEnvironment( const VFXForceEnvironment& environment, const VFXComponent& component );
            void setEnabled( bool bEnabled ) { _bEnabled = bEnabled ? SW_TRUE : SW_FALSE; }

            bool                 isEnabled() const { return _bEnabled == SW_TRUE; }
            bool                 isFinished() const;
            uint64               getStepCount() const;
            uint64               getSpawnedCount() const;
            uint32               getCPUAliveCount() const;
            ProcessorType        getSimulationTarget() const;
            const VFXEmitterDef& getDef() const { return *_pDef; }
            const hashed_string& getTexturePath() const { return _texturePath; }
            /** @brief 물리 씬에 충돌을 묻는 방출기면 true 입니다(깊이 충돌은 GPU 가 한다). */
            bool usesPhysicsCollision() const;
            /** @brief CPU 방출기가 마지막에 낸 입자입니다. 없거나 GPU 방출기면 nullptr 입니다. */
            const shared_ptr<const vector<GPUParticle>>& getParticles() const { return _pListParticle; }
            /** @brief GPU 방출기가 마지막에 낸 요청입니다. 내지 않았거나 CPU 방출기면 nullptr 입니다. */
            const VFXGPUEmitterRequest* findGPURequest() const { return _gpuRequest._pDef != nullptr ? &_gpuRequest : nullptr; }

            /** @brief 메시 로드를 다시 요청하고(이미 쥔 메시는 곧바로 `Ready`) 쥐고 있던 핸들을 돌려줍니다. 메시 방출기가 아니면 빈 핸들을 쥡니다. */
            [[nodiscard]] MeshHandle requestMesh();
            bool                     isMeshLoading() const { return _meshLoad.isLoading(); }
            void                     releaseMeshLoad() { _meshLoad = MeshHandle{}; }
            /**
             * @brief 메시가 다 온 뒤 인스턴스 배치와 머티리얼을 만들어 배치를 돌려줍니다. 메시 방출기가 아니거나 그릴 수 없으면(오류를 남긴다) nullptr 입니다.
             * @param effectPath 오류에 적을 효과 경로
             */
            MeshInstanceBatch* createMeshBatch( const AssetRef<VFXEffectDef>& effectPath );
            /** @brief 인스턴스 배치를 레지스트리에서 내리고 머티리얼을 놓습니다. */
            void releaseMeshBatch();
            /** @brief 메시 배치의 주인과 패스 · 레이어 값을 정합니다. 배치가 없으면 아무것도 하지 않습니다. */
            void setMeshOwner( const Component& owner, const PrimitiveRenderFlags& renderFlags );
            /**
             * @brief 메시 배치를 마지막에 낸 결과(`publish`)에 맞춥니다. 배치가 없으면 부르지 않습니다.
             * @details CPU 는 입자마다 그 입자의 인스턴스 칸에 쓰고 보이며, 이번에 죽은 칸은 숨긴다. GPU 는 컴퓨트가 칸을 쓰는 동안(요청이 있을 때)만 배치를 보인다.
             */
            void                     updateMeshBatch( const VFXComponent& component );
            const MeshInstanceBatch* findMeshBatch() const { return _meshBatch.get(); }
            float32                  getMeshRadius() const { return _meshRadius; }

        private:
            /** @brief 대상(`ProcessorType`)마다 하나뿐이다 — 둘을 함께 들 수 없다. */
            using Simulation = std::variant<VFXCPUSimulation, VFXGPUEmitter>;

            static Simulation makeSimulation( const shared_ptr<const VFXEmitterDef>& pDef, uint64 seed, float32 spawnScale );

        private:
            shared_ptr<const VFXEmitterDef>       _pDef; ///< 효과의 별칭 포인터(사본 없음) — 렌더 스레드가 쥔 동안 효과가 산다
            uint64                                _seed;
            Simulation                            _simulation;
            hashed_string                         _texturePath;
            shared_ptr<const vector<GPUParticle>> _pListParticle; ///< CPU 방출기가 마지막에 낸 입자
            SharedVectorPool<GPUParticle>         _particlePool;  ///< CPU 방출기의 입자 배열(패킷이 다 놓은 배열을 다시 쓴다)
            VFXGPUEmitterRequest                  _gpuRequest;    ///< GPU 방출기의 이번 요청(내지 않았으면 `_pDef` 가 nullptr)
            MeshHandle                            _meshLoad;      ///< 메시 로드(메시 방출기가 아니거나 내장 도형이면 빈 핸들)
            unique_ptr<CachedMaterialInstance>    _meshMaterial;  ///< 배치가 빌린다 — 배치보다 앞에 선언해 뒤에 놓인다
            unique_ptr<MeshInstanceBatch>         _meshBatch;
            VFXMeshSlotVisibility                 _meshVisibility;  ///< 살아 있는 입자의 칸만 보이게 둔다(CPU 메시 방출기)
            vector<uint32>                        _listSlotScratch; ///< 이번 틱 살아 있는 입자의 칸(`VFXCPUSimulation::writeInstanceSlots`) — 틱마다 다시 쓴다
            float32                               _meshRadius;      ///< 메시 원점에서 가장 먼 꼭짓점까지(크기 1 기준) — 항목 바운드에 곱한다
            uint8                                 _bEnabled : 1;
        };

        /** @brief 방출기의 입자(시뮬레이션 공간)를 월드로 옮기는 행렬입니다. */
        float4x4 getEmitterWorldMatrix( const Emitter& emitter ) const;

        /** @brief 덮은 값(`_listUserParameter`)과 효과의 기본값으로 방출기마다 사용자 값을 풀어 시뮬레이션에 넘깁니다. 효과에 없는 덮기는 오류를 남기고 무시합니다. */
        void applyUserParameters();

        /** @brief `_effectPath` 를 읽어 시뮬레이션을 다시 만듭니다. 재생은 멈춥니다. 경로가 비었거나 읽지 못하면 방출기가 없습니다. */
        void loadEffect();
        /** @brief 쥔 효과(`_pEffect`)로 방출기마다 시뮬레이션 대상을 정하고 시뮬레이션을 만듭니다. 재생은 멈춥니다. 효과가 없으면 방출기가 없습니다. */
        void rebuildSimulations();
        /** @brief 방출기마다 이번 틱의 결과를 내고(`Emitter::publish`) 메시 배치를 거기에 맞춥니다. */
        void publishParticles();
        /** @brief 방출기마다 시뮬레이션을 처음으로 되돌립니다. */
        void restartSimulations();
        /** @brief 방출기 가운데 하나라도 처음부터 지난 단계가 있으면(되감을 것이 있으면) true 입니다. */
        bool hasElapsedSteps() const;
        /**
         * @brief 메시 방출기마다 인스턴스 배치를 만들어 레지스트리에 올립니다. 등록 전(레지스트리 없음)이면 아무것도 하지 않습니다.
         * @details 방출기 메시를 워커가 아직 읽는 중이면 배치 없이 메시 도착을 기다리고(`PrimitiveRegistry::addAssetWaiter`), 다 오면 씬 프레임의 도착 단계가 다시 만든다.
         *          새 메시 핸들을 다 받은 뒤 옛 핸들을 놓는다 — 먼저 놓으면 약한 참조 캐시의 메시가 사라져 다시 읽는다.
         */
        void rebuildMeshEmitters();
        /** @brief 아직 읽는 중인 방출기 메시가 있으면 true 입니다. */
        bool isAnyMeshLoading() const;
        /** @brief 메시 도착을 기다리는 동안 씬 프레임마다 불립니다(`PrimitiveRegistry::addAssetWaiter`). 다 왔으면 배치를 만들고, 아직 기다리면 true 입니다. */
        static bool updateMeshLoadCompletion( Component& component, GameSeconds deltaTime );
        /** @brief 메시 방출기의 배치를 레지스트리에서 내리고 머티리얼을 놓습니다. */
        void releaseMeshEmitters();
        /** @brief 되풀이하는 방출기가 하나라도 있으면 true 입니다 — 저절로 끝나지 않는 효과다. */
        [[nodiscard]] bool isLooping() const;
        /** @brief 패스 · 레이어 값을 바꿉니다. 메시 입자 배치에는 바로 싣고, 빌보드 · 띠는 다음 수집(`SceneVFXProviderSubsystem::contributeParticles`)이 읽는다. */
        FUNCTION( TestCallable )
        void setRenderFlags( const PrimitiveRenderFlags& renderFlags );

    private:
        PROPERTY( Category = "VFX", DisplayName = "Effect", Tooltip = "Particle effect (.vfx.xml)" )
        AssetRef<VFXEffectDef> _effectPath;
        PROPERTY( NoSave )
        vector<Emitter> _listEmitter; ///< 효과의 방출기마다 하나(같은 순서). 효과를 읽지 못했으면 비어 있다
        PROPERTY( NoSave )
        VFXForceEnvironment            _forceEnvironment; ///< 이번 틱에 읽은 바람 · 힘장(방출기 모두가 나눠 받는다. 목록의 용량을 틱마다 다시 쓴다)
        shared_ptr<const VFXEffectDef> _pEffect;          ///< 읽은 효과(공유 캐시의 한 벌 — 사용자 파라미터의 기본값과 방출기 정의를 든다). 읽지 못했으면 nullptr
        PROPERTY( Category = "VFX", DisplayName = "User Parameters", Tooltip = "Overrides of the effect's user parameters by name" )
        vector<VFXUserParameterDef> _listUserParameter{};
        PROPERTY( NoSave )
        float4x4           _worldSpaceFrame;    ///< 월드 공간 입자의 기준 틀(재생 시작의 배율 · 자리) — 원점 이동을 따라간다
        PrimitiveRegistry* _pPrimitiveRegistry; ///< 등록된 씬의 프리미티브 레지스트리(빌림). 등록 전이면 nullptr
        PROPERTY( Category = "VFX", DisplayName = "Seed", Tooltip = "Random seed of the emitters; the same seed replays the same particles" )
        uint32 _seed{ 0 };
        /** @brief 모든 방출기의 패스 · 레이어 값입니다(언리얼 UParticleSystemComponent 도 UPrimitiveComponent 라 같은 칸을 갖는다). 빌보드 · 띠는 투명 패스에서만 그려 그림자 칸을 읽지 않는다. */
        PROPERTY( Category = "Rendering", DisplayName = "Render Flags", Tooltip = "Passes and render layers of every emitter (billboard and ribbon particles never cast shadows)" )
        PrimitiveRenderFlags _renderFlags{};
        PROPERTY( NoSave )
        float32 _spawnScale; ///< 지금 시뮬레이션을 지은 이펙트 품질 배율 — 다음 재생(`play`)이 지금 값과 견준다
        PROPERTY( Category = "Playback", DisplayName = "Play On Begin", Tooltip = "Start playing when gameplay begins" )
        uint8 _bPlayOnBegin : 1;
        PROPERTY( NoSave )
        uint8 _bPlaying : 1;
    };
} // namespace sw
