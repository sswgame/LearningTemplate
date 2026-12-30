/**
 * @file MeshComponent.h
 * @brief 메시를 그리는 SceneComponent 입니다(3D 렌더링). 프리미티브 레지스트리를 거쳐 GPUScene 으로 들어갑니다.
 * @details 레지스트리 번호는 코어 기반 `PrimitiveComponent` 가 가집니다. 레지스트리는 그 기반의 멤버만 부르고, 메시 칸은 이 타입의 포인터로 내줍니다(`PrimitiveRegistry::getAll`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Renderer/Interface/InstanceCameraFade.h"
#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/Rendering/Renderer/Interface/InstanceSpriteFrame.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AnimatedValue;
    class GameObject;
    class GameObjectManager;
    struct InstanceCustomData;
    struct MeshAssetFormat;

    class Material;
    class MaterialInstance;
    class Mesh;
    class PrimitiveRegistry;

    /**
     * @class MeshComponent
     * @brief GameObject 에 붙어 그려지는 메시입니다(월드 트랜스폼은 SceneComponent 에서 얻습니다).
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Mesh Component", Tooltip = "3D Static Mesh Renderer", Meta = "Icon=Cube" )
    class SW_API MeshComponent : public PrimitiveComponent
    {
    public:
        /**
         * @class FadeRamp
         * @brief 등장 비율(0 ~ 1)과 그 진행입니다: 숨긴 채 기다리기(`hold`), 서서히 나타나기(`start` · `step`), 다시 나타나라는 요청(`requestRestart`).
         * @details 게임 스레드가 쓴다. `requestRestart` 만 틱 중(워커)에도 부르므로 그 값만 원자값이다. 렌더 더티 표시와 씬 프레임 대기는 컴포넌트가 맡는다.
         */
        class SW_API FadeRamp
        {
        public:
            /** @brief 다 보이는 상태(비율 1)로 시작합니다. */
            FadeRamp();

            /** @brief 비율을 0 으로 두고 `start` 를 부를 때까지 머뭅니다. */
            void hold();
            /** @brief @p duration 동안 1 로 오르기 시작합니다. 다 보이던 것은 0 에서, 진행 중이던 것은 지금 값에서 잇는다. 시간이 0 이하면 바로 1 입니다. */
            void start( Duration duration );
            /**
             * @brief 램프를 한 걸음 나아갑니다. 1 에 닿았거나 오르는 중이 아니면 false, 아직이면 true 입니다.
             * @details 시간 0 인 걸음은 아무 것도 끝내지 않는다 — 텔레포트 직후 · 멈춘 프레임에 0 에서 오르기 시작한 램프가 끝난 것으로 굳으면 메시가 영영 보이지 않는다.
             */
            [[nodiscard]] bool step( float32 deltaSeconds );
            /** @brief 다시 나타나라고 표시합니다. 어느 스레드에서든 부릅니다. */
            void requestRestart() { _bRestartRequested.store( true, std::memory_order_release ); }
            /** @brief 표시된 요청을 꺼냅니다. 요청이 있었으면 true 입니다. */
            [[nodiscard]] bool takeRestartRequest() { return _bRestartRequested.exchange( false, std::memory_order_acq_rel ); }

            /** @brief 지금 비율입니다(0 = 그리지 않는다, 1 = 다 보인다). */
            float32 getAlpha() const { return _alpha; }
            /** @brief `hold` 뒤 `start` 를 기다리는 중이면 true 입니다. */
            bool isHeld() const { return _bHeld == SW_TRUE; }
            /** @brief 기다리거나 오르는 중이라 씬 프레임이 더 돌봐야 하면 true 입니다. */
            bool isPending() const { return isHeld() || _rate > 0.0f; }

        private:
            float32      _alpha;
            float32      _rate;              ///< 초당 오르는 비율(0 = 멈춤)
            atomic<bool> _bRestartRequested; ///< 워커가 쓴다. 비트필드에 두면 이웃 비트와 레이스다
            uint8        _bHeld : 1;
        };

        /**
         * @struct DrawProxy
         * @brief 그릴 때만 원래 메시를 대신하는 메시 · 머티리얼 · 인스턴스 한 벌입니다(임포스터 · HLOD). 메시가 비면 대신하지 않습니다.
         */
        struct DrawProxy
        {
            shared_ptr<Mesh>             _mesh{};
            Material*                    _pMaterial{ nullptr }; ///< 대리 그림을 건 쪽이 빌려 쥔다
            shared_ptr<MaterialInstance> _instance{};

            bool operator==( const DrawProxy& other ) const { return _mesh == other._mesh && _pMaterial == other._pMaterial && _instance == other._instance; }
        };

        REFLECT_BODY();

        /** @brief 메시와 머티리얼 없이 만듭니다. */
        explicit MeshComponent( GameObject& owner );
        /** @brief 기본 소멸자입니다(메시와 머티리얼 인스턴스의 shared_ptr 을 해제합니다). */
        ~MeshComponent() override = default;

        /** @brief 플레이가 시작될 때 렌더 에셋을 해석합니다. */
        void onBeginPlay() override;

        /**
         * @brief 렌더 에셋(메시, 머티리얼)을 해석합니다. 시작(`onBeginPlay`), 씬 초기화, 머티리얼 참조 변경이 부릅니다.
         * @details 파생 타입이 내용을 덧붙인다(스프라이트는 텍스처 인스턴스). 로드는 값만 채우므로 이 함수가 값을 에셋으로 바꾸는 곳이다.
         */
        virtual void resolveRenderAssets();
        /** @brief 읽은 메시 id 와 머티리얼 참조를 리소스로 해석합니다(`resolveRenderAssets`). 편집 중 되돌리기나 프리팹 드래그로 다시 만든 메시가 그려지게 합니다. */
        void onPostLoad() override { resolveRenderAssets(); }
        /** @brief 메시 에셋을 아직 읽는 중이면 true 입니다(그때 `getMesh()` 는 nullptr 이다). */
        bool isMeshLoading() const { return _meshLoad.isLoading(); }
        /** @brief 저장되는 메시 id 를 바꾸고 곧바로 해석합니다(프리미티브 이름 또는 `.mesh` 에셋 경로). */
        void setMeshID( string_view meshID );
        /** @brief 저장되는 메시 id 입니다(프리미티브 이름 또는 `.mesh` 에셋 경로). 비어 있으면 타입의 기본입니다. */
        const string& getMeshID() const { return _meshID.path(); }

        /** @brief 메시를 설정합니다. 저장되지 않는 런타임 지정이며, 메시 id 가 바뀔 때까지 유지됩니다. */
        void setMesh( shared_ptr<Mesh> mesh );
        /**
         * @brief 풀 반환: 메시 컴포넌트는 스스로 바꾸는 실행 상태가 없습니다 — 메시 · 보임 · 머티리얼을 바꾼 쪽(절단 · 외형 · 효과)이 자기 되돌리기에서 되돌립니다.
         * @details 스켈레탈 메시 · 구간 메시도 이것을 잇는다. 파생이 자기 실행 상태를 더하면 재정의한다.
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override { return SpawnStateReset::Reset; }
        /** @brief 메시를 반환합니다. */
        const shared_ptr<Mesh>& getMesh() const { return _mesh; }
        /** @brief 원시 메시 포인터를 반환합니다. */
        Mesh* getRawMesh() const { return _mesh.get(); }

        /** @brief 머티리얼을 설정합니다. 저장되지 않는 런타임 지정이며, 저장되는 참조는 `setMaterialPath` 로 정합니다. */
        void setMaterial( Material* pMaterial );
        /** @brief 머티리얼을 반환합니다. 없으면 렌더러가 씬 기본 머티리얼을 씁니다. */
        Material* getMaterial() const { return _materialSlot.get(); }

        /**
         * @brief 머티리얼 에셋 경로를 바꾸고 그 머티리얼을 잡습니다. 저장되는 참조이고, 빈 경로는 씬 기본 머티리얼입니다.
         * @details 언리얼의 `UMeshComponent::OverrideMaterials`, 유니티의 `Renderer.sharedMaterials` 에 해당한다. 런타임 지정(`setMaterial`)은
         *          저장되지 않으므로 씬이나 프리팹에 남길 머티리얼은 이 경로로 정한다.
         */
        void setMaterialPath( string_view path );
        /** @brief 저장되는 머티리얼 에셋 경로입니다. 비어 있으면 씬 기본 머티리얼입니다. */
        hashed_string getMaterialPath() const { return _materialPath.empty() ? hashed_string{} : hashed_string( _materialPath.c_str() ); }

        /** @brief 머티리얼 인스턴스를 설정합니다. */
        void setMaterialInstance( shared_ptr<MaterialInstance> instance );
        /** @brief 머티리얼 인스턴스를 반환합니다. */
        const shared_ptr<MaterialInstance>& getMaterialInstance() const { return _materialInstance; }
        /**
         * @brief 이 메시 전용 머티리얼 인스턴스입니다. 없으면 메시 머티리얼에서 만들어 겁니다(언리얼 `CreateDynamicMaterialInstance`). 머티리얼이 아직 없으면 nullptr 입니다.
         * @details 값을 얹는 쪽(외형 · 얼굴 주름 · 벨트 흐름)이 모두 이 하나를 나눠 쓴다. 게임 스레드에서 부릅니다.
         */
        MaterialInstance* getOrCreateMaterialInstance();
        /** @brief `material.<파라미터>` 는 머티리얼 인스턴스의 실수 파라미터입니다(덮어쓰지 않던 값은 `_bUnset`). 그 밖은 리플렉션 경로입니다. */
        [[nodiscard]] bool readAnimatedValue( string_view path, AnimatedValue& outValue ) const override;
        bool               writeAnimatedValue( string_view path, const AnimatedValue& value ) override;
        /** @brief 원시 머티리얼 인스턴스 포인터를 반환합니다. */
        MaterialInstance* getRawMaterialInstance() const { return _materialInstance.get(); }

        /**
         * @brief 대리 그림을 겁니다. 빈 값(`DrawProxy{}`)이면 원래대로입니다. 같은 값이면 아무것도 하지 않습니다.
         * @details 게임이 매 프레임 쓰는 값(자리 · 보임 · 머티리얼 인스턴스)과 따로 들어 서로 덮지 않는다. 경계 · 내비 · 픽킹은 원래 메시를 본다. 렌더 수집(`GPUSceneBuilder`)만 읽는다.
         */
        void setDrawProxy( DrawProxy proxy );
        /** @brief 렌더 수집이 그릴 메시입니다. */
        const shared_ptr<Mesh>& getDrawMesh() const { return _drawProxy._mesh != nullptr ? _drawProxy._mesh : _mesh; }
        /** @brief 렌더 수집이 쓸 머티리얼입니다. */
        Material* getDrawMaterial() const { return _drawProxy._mesh != nullptr ? _drawProxy._pMaterial : _materialSlot.get(); }
        /** @brief 렌더 수집이 쓸 머티리얼 인스턴스입니다. */
        const shared_ptr<MaterialInstance>& getDrawMaterialInstance() const { return _drawProxy._mesh != nullptr ? _drawProxy._instance : _materialInstance; }

        /**
         * @brief GPU 회전 애니메이션 시드를 설정합니다(0 이면 애니메이션 없음).
         * @details 0 이 아니면 GPUScene 인스턴스에 실려 `instance_animation.hlsl` 이 이 값을 해시해
         *          인스턴스마다 다른 각속도로 회전을 적용한다. CPU 는 매 프레임 트랜스폼을 다시 쓰지 않아도
         *          되고, 회전은 전적으로 컴퓨트가 만든다. 시드가 다르면 속도도 다르므로 보통 인덱스 + 1 을 준다.
         */
        void setGPUSpinSeed( uint32 seed );
        /** @brief setGPUSpinSeed 로 정한 값입니다(0 이면 GPU 회전 없음). */
        uint32 getGPUSpinSeed() const { return _gpuSpinSeed; }
        /** @brief setVertexAnimationPhase 로 정한 값입니다. */
        float32 getVertexAnimationPhase() const { return _vertexAnimationPhase; }
        /**
         * @brief 이 컴포넌트가 그리는 GPU 스킨 결과의 칸(`AnimationSkinAllocation`)입니다. 빌더가 `GPUInstance::_skinSlot` 으로 옮깁니다. 스킨 결과를 그리지 않으면 무효입니다.
         * @details 스킨 결과는 메시가 아니라 칸마다 하나다 — 유닛(`SkeletalMeshComponent`)과 군중 묶음이 칸을 갖고, 구간 컴포넌트는 따르는 주 메시의 칸을 그린다.
         */
        virtual uint32 getSkinSlot() const { return constant::InvalidIndex::kUint32; }
        /**
         * @brief 화면 속도의 움직임 기록 열쇠입니다(컴포넌트 일련번호 << 16 | 순간이동 차례). 빌더가 `GPUInstance::_motionKey` 로 옮기고 렌더 쪽 기록이 지난 월드 행렬을 이 열쇠로 찾는다.
         * @details 순간이동이 차례(`getTeleportSerial`)를 올려 열쇠가 바뀌면 그 프레임은 기록이 없어 속도가 카메라 움직임뿐이다 — 언리얼 `ETeleportType` 이 이전 변환을 버리는 것과 같다.
         *          일련번호는 프로세스에서 하나뿐이라(`Component::getComponentID`) 지운 컴포넌트의 자리를 새 컴포넌트가 물려받지 않는다.
         */
        uint64 getMotionHistoryKey() const;

        /**
         * @brief GPU 인스턴스에 실을 스프라이트 프레임(UV 사각형) · 색 · 픽셀 스냅 단위입니다. 빌더가 담아(`GPUSpriteInstanceData::make`) `GPUInstance::_sprite` 로 옮깁니다.
         * @details 기본값(텍스처 전체, 흰색)이면 아무 일도 하지 않는다. 읽는 셰이더는 sprite_2d.hlsl 이고, 값을 정하는 쪽은 파생 타입
         *          (`SpriteComponent`)이다. 그래서 세터는 protected 이다(읽는 셰이더가 없는 메시에 색을 줄 수 있는 것처럼 보이지 않게 하려는 것이다).
         */
        const InstanceSpriteFrame& getSpriteFrame() const { return _spriteFrame; }
        /**
         * @brief 인스턴스 사용자 값 @p index (0 또는 1)를 정합니다(언리얼 `SetCustomPrimitiveDataVector4`). 파일도 머티리얼 인스턴스도 없이 인스턴스마다 다른 값을 머티리얼 셰이더에 줍니다.
         * @details 머티리얼이 같으면 값이 달라도 한 배치이고, 값이 달라졌을 때만 그 인스턴스가 더티가 된다. 뜻은 읽는 셰이더가 정한다(`instance_custom_color.hlsl`). 번호가 틀리면 오류입니다.
         */
        void setCustomData( uint32 index, const float4& value );
        /** @brief 빌더가 `GPUInstance::setCustomData` 로 옮기는 사용자 값입니다. */
        InstanceCustomData getInstanceCustomData() const;
        /**
         * @brief 2D 픽셀 스냅 단위(에셋 픽셀 하나의 월드 길이 = 1 / PPU, 0 이면 끔)를 정합니다. 값이 달라졌을 때만 렌더 상태를 더티로 표시합니다.
         * @details 픽셀 퍼펙트 카메라가 줌이 바뀔 때 씬의 모든 메시에 알리고, 새로 등록되는 메시는 카메라 레지스트리의 값을 읽는다. 읽는 셰이더는 sprite_2d 이다.
         */
        void setPixelSnapUnit( float32 unit );

        /** @brief 투명 큐의 정렬 키를 반환합니다. 0 은 기본(`Default` 레이어, 순서 0)입니다. */
        uint32 getSortKey() const { return _sortKey; }

        /**
         * @brief 실행 중에 움직이지 않는 메시인지 반환합니다(언리얼 `EComponentMobility::Static` 자리, 기본은 움직인다).
         * @details 정적 메시는 서 있는 점광 · 스폿의 그림자 캐시(`gv_shadowCache`)에 한 번 그려지고 프레임마다 다시 그려지지 않는다. 정적 메시를 움직이거나
         *          더하고 빼면 캐시가 다시 그려지므로 틀린 그림은 나지 않지만 이득이 사라진다(`GPUSceneBuilder` 의 정적 그림자 세대). 배치 키라 정적과 움직이는 메시는 다른 배치다.
         */
        bool isStatic() const { return _bStatic == SW_TRUE; }
        /** @brief 정적 여부를 정합니다. 배치 키와 정적 그림자 세대가 바뀌므로 레지스트리에 집합 변경을 알립니다. */
        void setStatic( bool bStatic );

        /**
         * @brief 잠깐 거는 강조(상호작용 외곽선 · 감각 모드)를 정합니다. 빌더가 `GPUInstance::_highlight` 로 옮기고 강조 패스(highlight_outline.hlsl)가 그립니다.
         * @details 배치 키가 아니라 인스턴스 내용이라 켜고 꺼도 배치를 다시 나누지 않는다. 저장하지 않는 런타임 값이고 상호작용 쪽(`InteractableComponent`)이 정한다.
         *          None 으로 끄면 실루엣 칸(`setSilhouette`)이 다시 보인다. @p color 는 선형이다. 불투명 배치만 그린다(반투명 메시는 강조 패스가 보지 않는다).
         */
        void setHighlight( InstanceHighlightStyle style, const float3& color, float32 opacity = 1.0f );
        /**
         * @brief 늘 거는 실루엣 강조를 정합니다(`OcclusionSilhouetteComponent`). `setHighlight` 가 None 일 때만 보인다.
         * @details 칸을 나눠 두어 상호작용 강조가 꺼지면 누가 다시 걸지 않아도 실루엣이 돌아온다(언리얼은 CustomDepth 와 오버레이 강조가 서로 다른 칸이다).
         *          메시가 플레이 뒤에 붙으면 시작(`onBeginPlay`)에서 같은 오브젝트의 실루엣 컴포넌트 값을 받는다.
         */
        void setSilhouette( const InstanceHighlight& silhouette );
        /** @brief 실제로 그리는 강조입니다. `setHighlight` 가 None 이 아니면 그 값, 아니면 실루엣 칸입니다. GPU 칸으로 담는 일은 렌더러가 한다(`GPUInstanceHighlight::pack`). */
        const InstanceHighlight& getHighlight() const { return _highlight._style != InstanceHighlightStyle::None ? _highlight : _silhouette; }

        /**
         * @brief 그림자 · 메인 패스 · 캡처에서 그릴지와 렌더 레이어 · 조명 채널입니다(`PrimitiveRenderFlags`, 인스턴스 배치와 같은 형식).
         * @details 빌더가 `GPUInstance::_instanceFlags` 로 옮기고 GPU 컬링이 뷰마다 거른다. 배치 키가 아니라 인스턴스 내용이라 바꿔도 배치를 다시 나누지 않고 그 칸만 올린다.
         */
        void                        setRenderFlags( const PrimitiveRenderFlags& renderFlags );
        const PrimitiveRenderFlags& getRenderFlags() const { return _renderFlags; }

        /** @brief 바운드 반지름(메시 공간)의 최솟값을 설정합니다. 메시가 아는 경계보다 작으면 메시의 값이 쓰이므로 키우기만 합니다. */
        void setBoundsRadius( float32 radius );
        /** @brief 바운드 반지름(메시 공간)입니다. 설정한 값과 메시의 경계(`Mesh::getBoundingRadius`) 중 큰 쪽입니다. 월드 반지름은 `tryGetWorldBounds` 가 반환합니다. */
        virtual float32 getBoundsRadius() const;
        /** @brief 경계 구의 중심(메시 공간 — 메시 경계 상자의 중심, 메시가 없으면 원점)입니다. */
        float3 getLocalBoundsCenter() const;
        /** @brief 메시 상자 중심을 월드로 옮긴 점을 중심으로, 반지름(`getBoundsRadius`)에 월드 행렬의 최대 축 스케일을 곱한 구를 반환합니다. GPU 컬링도 같은 값을 씁니다. */
        bool tryGetWorldBounds( float3& outCenter, float32& outRadius ) const override;
        /** @brief 메시 공간의 경계(`Mesh::getLocalBoundsMin/Max`, 메시가 없으면 단위 상자)를 월드로 옮긴 상자를 반환합니다. */
        bool tryGetWorldBox( AABB& outBox ) const override;
        /** @brief 씬 @p manager 의 보이는 메시를 모두 덮는 월드 상자를 @p outBounds 에 담습니다(초상화 · 썸네일의 카메라 맞춤). 메시가 읽힌 것이 하나도 없으면 false 입니다. 게임 스레드에서 부릅니다. */
        [[nodiscard]] static bool tryComputeVisibleBounds( const GameObjectManager& manager, AABB& outBounds );
        /** @brief 메시가 아직 없으면 그 자리에서 읽어 잽니다. 읽지 못하면 크기가 없다(false). */
        bool tryComputeStreamingBounds( AABB& outBox ) const override;

        /**
         * @brief 그릴 메시 구간(`MeshSection`)의 이름을 정합니다. 비면 메시 전체를 그립니다. 저장됩니다(PROPERTY).
         * @details 한 메시의 구간마다 컴포넌트가 하나다(머티리얼이 구간마다 다르다). 스킨드 메시는 구간 컴포넌트(`MeshSectionComponent`)가 같은 메시 객체를 그려
         *          포즈 · 스킨 · 모프가 한 벌이다. 메시에 없는 이름이면 그리지 않고 해석할 때 오류를 남긴다.
         */
        void          setSectionName( const hashed_string& sectionName );
        hashed_string getSectionName() const { return _sectionName; }
        /**
         * @brief 메시 id 와 구간 이름을 함께 바꿉니다. 이름을 먼저 적고 메시를 해석하므로 새 메시를 새 이름으로 한 번만 대조한다.
         * @details `setMeshID` 뒤에 `setSectionName` 을 부르면 그 사이에 새 메시를 옛 이름으로 대조한다. 결정적 실행처럼 메시가 요청한 자리에서 도착하면
         *          `MeshComponent.MeshNoSectionComponent` 오류가 난다. 구간을 그리는 메시를 다른 메시로 바꾸는 쪽(외형의 몸 바꾸기)은 이것을 쓴다.
         */
        void setMeshIDAndSection( string_view meshID, const hashed_string& sectionName );
        /**
         * @brief 그릴 인덱스 범위입니다. 구간 이름이 비면 (0, 0)(메시 전체 = LOD 0)이고 true, 메시에 그 구간이 없거나 구간이 비었으면 false(그리지 않는다)입니다.
         *        LOD 단계(`setLODIndex`)가 1 이상이면 그 단계의 범위(`Mesh::getLODs`, 그릴 인덱스 흐름 기준)입니다.
         * @details 렌더 수집(`GPUSceneBuilder::fillCandidateFromPrimitive`)이 워커에서 부르므로 로그를 남기지 않는다 — 오류는 `resolveRenderAssets` 가 남긴다.
         */
        [[nodiscard]] bool tryGetDrawSection( uint32& outFirstIndex, uint32& outIndexCount ) const;
        /**
         * @brief 그릴 LOD 단계를 정합니다(0 = 원본). 메시의 단계 수를 넘으면 가장 낮은 단계입니다. 바뀌면 렌더 상태를 더티로 표시합니다(저장하지 않는 런타임 값).
         * @details 단계는 메시 LOD 고르기(`MeshLODSubsystem`)가 화면 크기로 정한다. 단계가 하나뿐인 메시에는 뜻이 없다.
         */
        void setLODIndex( uint32 lodIndex );
        /** @brief 지금 그리는 LOD 단계입니다(0 = 원본). */
        FUNCTION( Watch = "Mesh.LODIndex", Tooltip = "Current LOD level of the target's first mesh component" )
        uint32 getLODIndex() const { return _lodIndex; }
        /**
         * @brief 이 컴포넌트의 스킨 결과가 없어도 되는지(어느 뷰의 절두체에도 없다)를 정합니다. 메시 LOD 고르기(`MeshLODSubsystem`)가 단계와 함께 적는다(저장하지 않는 런타임 값).
         * @details 변형 풀(`GPUDeformPool`)이 모자라면 없어도 되는 칸은 남는 자리에만 놓인다 — 화면 밖 유닛이 화면 안 유닛의 결과 자리를 차지하지 않는다.
         *          자리가 남으면 지금처럼 모두 놓인다. 메시가 바뀌면 거짓으로 돌아간다(`onMeshAssigned`).
         */
        void setSkinResultOptional( bool bOptional ) { _bSkinResultOptional = bOptional ? SW_TRUE : SW_FALSE; }
        bool isSkinResultOptional() const { return _bSkinResultOptional == SW_TRUE; }
        /**
         * @brief 1인칭 시점인지를 정합니다(저장하지 않는 런타임 값). 구간의 시점 가시성(`MeshViewVisibility`)이 이 값으로 보이고 숨습니다.
         * @details VRM firstPerson 의 자리다(1인칭 카메라에 머리 · 머리카락이 걸리지 않게). 1인칭에서 `ThirdPersonOnly` 구간은 주 화면에서만 빠지고 그림자 · 캡처에는
         *          남는다(`isHiddenFromMainView`).
         */
        void setFirstPersonView( bool bFirstPerson );
        bool isFirstPersonView() const { return _bFirstPersonView == SW_TRUE; }
        /** @brief 오브젝트의 메시 컴포넌트를 1인칭 시점에 맞추고 `GameObjectEvents::_firstPersonViewChanged` 를 냅니다(카메라가 1인칭으로 들어가고 나올 때 게임 스레드, 틱 밖에서 부른다). */
        static void setFirstPersonViewOnObject( const GameObject& owner, bool bFirstPerson );
        /** @brief 그리는 구간이 지금 시점(1인칭 · 3인칭)에 있는 것인지입니다. 거짓이면 그림자까지 그리지 않습니다(3인칭의 `FirstPersonOnly`). 구간이 없으면 늘 참입니다. */
        bool isVisibleInCurrentPerson() const;
        /**
         * @brief 구간 태그 없이 이 메시를 주 화면에서만 감춥니다(저장하지 않는 런타임 값 — 1인칭의 투구 · 머리카락 · 얼굴 장식 · 몸의 무기).
         * @param bCastHiddenShadow 감춘 동안 그림자를 남길지(언리얼 `bCastHiddenShadow`). 시점 모델이 대신 그리는 부품은 거짓 — 남기면 안 보이는 몸의 총이 손에 든 총에 그림자를 드리운다.
         */
        void setHiddenFromMainView( bool bHidden, bool bCastHiddenShadow );
        /** @brief 주 화면에서 감춘 동안 그림자를 드리우는지입니다(`setHiddenFromMainView`). */
        bool castsHiddenShadow() const { return _bCastHiddenShadow == SW_TRUE; }
        /**
         * @brief 주 화면에서만 감추는지입니다(`setHiddenFromMainView` 했거나 1인칭의 `ThirdPersonOnly` 구간). 렌더 텍스처 캡처(거울 · CCTV)는 그리고, 그림자는 `castsHiddenShadow` 가 정합니다(언리얼 Owner No See).
         * shortcut: 화면 사각형 뷰(분할 화면)도 주 화면 패스라 다른 플레이어에게도 감춰진다, 뷰에 주인 칸이 생기면 뷰마다 가른다.
         */
        bool isHiddenFromMainView() const;
        /**
         * @brief 등장 비율(0 ~ 1)입니다. 1 이면 다 보이고, 0 이면 그리지 않습니다. 그 사이는 디더로 그 비율만큼의 픽셀만 그립니다(`GPUInstance::_appearance`).
         * @details 비동기로 읽은 메시가 도착하면 0 에서 `_appear` 동안 1 로 오른다(한 프레임에 튀지 않게). 플레이 전 씬(에디터 편집 · 로드 중)은 바로 1 이다. 캐릭터는 애니메이션이 준비될 때까지 0 에 머문다
         *          (`pollReadyToAppear`). 바로 보이는 메시(내장 도형, 이미 읽은 에셋)는 1 그대로다.
         */
        float32 getFadeAlpha() const { return _fadeRamp.getAlpha(); }
        /**
         * @brief 순간이동(`SceneComponent::teleportTo`)했을 때 `_bAppearOnTeleport` 면 새 자리에서 다시 나타납니다. 틱 중(워커)에도 불리므로 표시만 하고, 씬 프레임의
         *        도착 단계가 등장을 시작한다.
         */
        void                      onTeleported( TeleportType type ) override;
        const InstanceCameraFade& getCameraFade() const { return _cameraFade; }
        /** @brief 오브젝트의 모든 메시 컴포넌트에 카메라 가림 값을 정합니다. */
        static void setCameraFadeOnObject( const GameObject& owner, const InstanceCameraFade& fade );

        /** @brief 가시 여부를 설정합니다. 같은 값이면 아무것도 하지 않습니다(렌더 상태를 더럽히지 않는다). */
        void setVisible( bool bVisible );
        /** @brief 가시 여부를 반환합니다. */
        bool isVisible() const { return _bVisible == SW_TRUE; }
        /** @brief 오브젝트의 모든 메시 컴포넌트를 `setVisible` 합니다. */
        static void setVisibleOnObject( const GameObject& owner, bool bVisible );

        /**
         * @brief 렌더 스냅샷이 다시 읽어야 할 상태로 표시합니다.
         * @details 세터, PROPERTY 편집, 월드 트랜스폼 갱신이 모두 이 함수로 모인다. 렌더러가 매 프레임
         *          전부 훑어 "뭐가 바뀌었나"를 되묻는 대신, 바꾼 쪽이 알린다.
         */
        void markRenderStateDirty();
        /** @brief 건 메시의 정점을 제자리에서 바꾼 뒤 부릅니다(`Mesh::setDynamicVertices`). 그 메시를 따라 그리는 구간 컴포넌트도 바운드를 다시 읽습니다. */
        void markMeshGeometryDirty();
        /** @brief 인스펙터나 직렬화가 PROPERTY 를 바꾸면 렌더 상태를 더티로 표시합니다. */
        void onPropertyChanged( PropertyName propertyName ) override;
        /**
         * @brief 쓰지 않습니다(`final`). 메시는 월드가 바뀌면 트랜스폼 슬롯에 적힌 프리미티브 번호로 레지스트리에 바로 더티를 기록합니다.
         * @details 생성자에서 이 훅의 알림을 끈다. 틱 뒤 적용이 움직인 메시마다 컴포넌트를 일일이 거치지 않게 하려는 것이다. 파생 타입이
         *          덮어써도 불리지 않으므로 아예 막는다.
         */
        void onWorldTransformUpdated() final {}

    protected:
        /** @brief `_meshID` 가 비었을 때의 메시 id 입니다. 빈 문자열이면 단위 큐브입니다(`PrimitiveMeshBuilder::getOrCreatePrimitive`). */
        virtual string_view getDefaultMeshID() const { return {}; }
        /** @brief 지금 그릴 메시 id 입니다(`_meshID`, 비었으면 `getDefaultMeshID`). */
        string_view getEffectiveMeshID() const { return _meshID.empty() ? getDefaultMeshID() : string_view{ _meshID }; }
        /**
         * @brief 스프라이트 프레임(UV 사각형)과 색을 바꿉니다. 값이 달라졌을 때만 렌더 상태를 더티로 표시하므로, 같은 프레임을 다시 넣는 애니메이터는 비용이 없습니다.
         * @details 픽셀 스냅 단위는 그대로 둔다(픽셀 퍼펙트 카메라가 `setPixelSnapUnit` 으로 정한다).
         */
        void setSpriteFrame( const float4& uvRect, const float4& tint );
        /** @brief 메시를 바꾸되 따라 그리는 구간 컴포넌트에 알리지 않습니다 — 구간 컴포넌트가 자기 원본을 따라갈 때 쓴다(서로 알리며 돌지 않게). */
        void assignMeshWithoutFollowers( shared_ptr<Mesh> mesh );
        /**
         * @brief `_mesh` 를 바꾼 뒤 부릅니다 — 구간 이름을 확인하고, LOD 단계를 원본으로 돌리고, 메시의 단계가 여럿이면 LOD 목록에 걸고(아니면 뗀다), 렌더 상태를 더티로 표시합니다.
         * @details 메시를 바꾸는 길(해석 · 도착 · 런타임 지정 · 구간 따라가기)이 모두 이 함수로 모인다 — 한 길이라도 빠지면 LOD 목록에 남은 메시가 옛 단계를 그린다.
         *          메시에서 값을 끌어내는 파생 타입(스켈레탈의 스킨 원본)은 덮어써 같은 자리에서 다시 정한다. 그래야 메시가 어느 길로 언제 오든 같은 값이 된다.
         */
        virtual void onMeshAssigned();
        /**
         * @brief 나타날 준비가 됐는지 묻습니다(씬 프레임마다, 게임 스레드, 등장을 미루는 동안). 기본은 늘 준비됨입니다.
         * @details 캐릭터(스켈레탈 메시)는 붙은 애니메이터의 클립이 다 읽혔을 때 준비된다 — 애니메이션 없이 기본 자세로 한 프레임이라도 보이지 않게.
         *          묻는 김에 기다리던 쪽을 마무리해도 된다(애니메이터가 그래프를 짓고 시작 상태를 재생한다).
         */
        virtual bool pollReadyToAppear() { return true; }
        /** @brief 등장 비율을 0 으로 두고 `pollReadyToAppear` 가 true 가 될 때까지 기다렸다가 나타납니다(파생 타입이 준비가 늦어질 때 부릅니다). */
        void holdFadeUntilReady();
        /** @brief 프리미티브 레지스트리에 자기를 등록합니다. 여기서 타입이 한 번 확정됩니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 프리미티브 레지스트리에서 자기를 제거하고, 잡아 둔 머티리얼 참조를 해제합니다. 여러 번 불러도 안전합니다. */
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 소유 오브젝트가 켜지거나 꺼지면 렌더 상태를 더티로 표시합니다(스냅샷 포함 여부가 바뀝니다). */
        void onOwnerActiveInHierarchyChanged() override;
        /**
         * @brief `_materialPath` 의 머티리얼을 캐시에서 잡아 등록합니다. 이미 그 경로를 잡았으면 아무것도 하지 않습니다.
         * @details 로드는 값만 채우므로 시작(`onBeginPlay`), 씬 초기화, 프로퍼티 편집, 세터가 이 함수를 부른다(`resolveRuntimeMesh` 와 같은 역할이다).
         *          컴포넌트는 디바이스를 모르므로 디바이스 없이 잡고 GPU 업로드를 캐시에 맡긴다(`MaterialCache::AcquireMode::Draw`).
         *          새 것을 등록한 뒤에 이전 것을 해제한다. 해제하는 순간 캐시가 지울 수 있기 때문이다. 경로가 비면 런타임 지정(`setMaterial`)은 건드리지
         *          않는다(잡아 둔 것이 있을 때만 해제하고 비운다).
         */
        void resolveMaterialAsset();
        /**
         * @brief 정점 애니메이션(VAT) 시간 오프셋(초)을 정합니다. 메시에 VAT 가 걸려 있을 때만 셰이더가 읽습니다(`GPUInstance::_vertexAnimationPhase`).
         * @details 셰이더는 VAT 시계에 이 값을 더한 시점의 프레임을 그린다. 군중 시스템이 VAT 로 넘길 때 한 번 기록한다(저장하지 않는 런타임 값이다).
         */
        void setVertexAnimationPhase( float32 phaseSeconds );
        /**
         * @brief 투명 큐의 정렬 키입니다(`Render2DSettings::makeSortKey`: 정렬 레이어와 레이어 안 순서). 0 은 `Default` 레이어, 순서 0 입니다.
         * @details 투명 물체는 이 키가 작은 것부터 그려지고, 키가 같을 때만 깊이로 구분한다(유니티의 `Renderer.sortingLayerID` 와 `sortingOrder`).
         *          저장하지 않는다. 저장되는 이름과 순서는 파생 타입(`SpriteComponent`)이 가지고 있다가 여기로 변환해 넣는다. 불투명은 이 키를 보지 않는다.
         */
        void setSortKey( uint32 sortKey );

    private:
        /**
         * @class MaterialSlot
         * @brief 그릴 머티리얼 하나입니다: 저장되는 경로로 캐시에서 빌린 것(`setResolved`)이거나 런타임에 지정한 것(`assign`)입니다.
         * @details 마지막으로 해석한 요청 경로를 함께 든다. 누락 머티리얼로 대체한 뒤에도 같은 요청을 다시 시도하거나 경고하지 않는다.
         */
        class SW_API MaterialSlot
        {
        public:
            /** @brief 머티리얼 없이 만듭니다. */
            MaterialSlot();

            /** @brief 지금 머티리얼입니다(없으면 nullptr). */
            Material* get() const { return _pMaterial; }
            /** @brief @p path 를 이미 해석했으면 true 입니다. */
            bool isResolved( const hashed_string& path ) const { return _resolvedPath == path; }
            /** @brief 런타임 지정입니다. 빌린 것은 다음 `setResolved` · `release` 까지 그대로 쥔다. */
            void assign( Material* pMaterial ) { _pMaterial = pMaterial; }
            /** @brief @p path 를 해석해 빌린 값을 넘겨받습니다. 새 것으로 바꾼 뒤에 옛 것을 반납한다 — 반납하는 순간 캐시가 지울 수 있다. */
            void setResolved( const hashed_string& path, MaterialCache::Handle handle );
            /** @brief 빌린 것을 반납하고 해석한 경로를 잊습니다. 빌린 것이 없으면 런타임 지정은 남는다. */
            void release();

        private:
            Material*             _pMaterial;
            MaterialCache::Handle _handle; ///< 인스펙터가 `_materialPath` 를 먼저 고쳐 써도 빌린 경로로 반납한다
            hashed_string         _resolvedPath;
        };

        /** @brief 메시 로드 · 등장 대기 · 등장 진행 동안 씬 프레임마다 불립니다(`PrimitiveRegistry::addAssetWaiter`). 아직 할 일이 있으면 true 입니다. */
        static bool updateLoadCompletion( Component& component, GameSeconds deltaTime );
        /** @brief 끝난 메시 로드의 결과를 메시로 삼고 핸들을 놓습니다. 실패면 메시 없이 둔다. */
        void applyMeshLoad();
        /** @brief 메시를 바꾸고(`onMeshAssigned`) 그 메시를 따라 그리는 구간 컴포넌트(`MeshSectionComponent`)에 알립니다. */
        void assignMesh( shared_ptr<Mesh> mesh );
        /** @brief 구간 이름이 지금 메시에 있는지 보고, 없으면 오류를 남깁니다(그리지 않는다 — `tryGetDrawSection`). 메시가 바뀌거나 이름이 바뀔 때 부릅니다. */
        void validateSectionName() const;
        /** @brief 씬 프레임이 `updateLoadCompletion` 을 부르게 겁니다. 아직 등록 전이면 `onRegister` 가 겁니다. */
        void registerAssetWaiter();
        /** @brief 등장 대기와 진행을 한 프레임 나아갑니다. 아직 할 일이 있으면 true 입니다. */
        bool advanceFade( GameSeconds deltaTime );
        /**
         * @brief `_meshID` 를 메시로 해석합니다. `.mesh` 경로이면 메시 캐시에 로드를 요청하고(`MeshCache::request`), 아니면 내장 도형을 씁니다.
         * @details 현재 메시가 현재 id 로 잡은 것이면 그대로 둔다(`_resolvedMeshID`. 머티리얼의 `MaterialSlot::isResolved` 와 같은 규칙이다).
         *          "메시가 있으면 그대로"로 판정하면 id 를 바꿔도(인스펙터, 붙여넣기, 되돌리기) 이전 메시를 그린다. 비어 있으면 타입의
         *          기본(`getDefaultMeshID`)을 쓴다. 메시는 단위 큐브, 스프라이트는 사각형이다.
         *
         *          에셋이 아직 읽는 중이면 메시 없이 둔다(그리지 않는다 — 기본 메시로 대신 그리지 않는다). 도착하면 씬 프레임의 `AssetArrival` 단계가
         *          메시를 넣고 렌더 에셋을 다시 해석한다(`resolveRenderAssets` — 파생 타입의 스킨 사본도 그때 만든다). 읽지 못한 에셋은 메시 없이 남는다.
         */
        void resolveRuntimeMesh();
        /** @brief `_appear` 동안 서서히 나타나기 시작합니다(`FadeRamp::start`). 씬이 플레이 전이면 바로 다 보입니다. */
        void beginFadeIn();
        /**
         * @brief 카메라 가림 값을 정합니다(카메라 디렉터가 가린 물체에 프레임마다 준다). 값이 바뀔 때만 렌더 상태를 더티로 표시합니다.
         * @details 등장 비율과 따로 든다. 등장 디더는 그림자도 함께 버리지만 가림 디더는 카메라 뷰에서만 버려 벽의 그림자가 남는다(binding.hlsli 8-1 절).
         */
        void setCameraFade( const InstanceCameraFade& fade );

    private:
        PROPERTY( NoSave )
        shared_ptr<Mesh> _mesh;
        MeshHandle       _meshLoad; ///< 읽는 중인 메시 에셋 로드다(저장하지 않는다). 끝나면 `applyMeshLoad` 가 놓는다
        PROPERTY( NoSave )
        MaterialSlot _materialSlot;
        PROPERTY( NoSave )
        shared_ptr<MaterialInstance> _materialInstance;
        PROPERTY( NoSave )
        DrawProxy _drawProxy;
        /** @brief 저장되는 메시 id 입니다(`.mesh` 경로나 내장 도형 이름 — 메시 종류의 `MeshAssetFormat::kArrBuiltinName`). */
        PROPERTY( Category = "Rendering", DisplayName = "Mesh Asset", Tooltip = "Mesh asset path or built-in shape name" )
        AssetRef<MeshAssetFormat> _meshID;
        /**
         * @brief 저장되는 머티리얼 참조입니다. 비면 씬 기본 머티리얼이다.
         * @details 예전에는 `hashed_string` 이라 빈 값이 `"None"` 으로 저장됐다 — 그 글은 머티리얼이 아니므로 이제 로드 오류다(데이터는 빈 글로 옮겼다).
         */
        PROPERTY( Category = "Rendering", DisplayName = "Material", Tooltip = "Material asset; empty uses the scene default" )
        AssetRef<Material> _materialPath;
        PROPERTY( NoSave )
        hashed_string _resolvedMeshID; ///< `_mesh` 가 어느 메시 id 의 것인지 나타낸다(저장하지 않는다). 현재 id 와 다르면 다시 잡는다
        PROPERTY( Category = "Rendering", DisplayName = "Bounds Radius", Tooltip = "Bounding sphere radius", Min = 0.0, Units = m )
        float32 _boundsRadius{ 0.866f };
        PROPERTY( Category = "Rendering", DisplayName = "GPU Spin Seed", Tooltip = "Non-zero makes the GPU spin this instance; the seed picks its speed" )
        uint32 _gpuSpinSeed{ 0 };
        PROPERTY( Category = "Rendering", DisplayName = "Section", Tooltip = "Mesh section to draw (material section of an imported model); empty draws the whole mesh" )
        hashed_string _sectionName{};
        /** @brief GPU 인스턴스의 스프라이트 슬롯 값입니다(담기 전). 저장하지 않으며, 파생 타입의 저장되는 값(프레임, 색)에서 만듭니다. */
        PROPERTY( NoSave )
        InstanceSpriteFrame _spriteFrame;
        PROPERTY( Category = "Rendering", DisplayName = "Custom Data 0", Tooltip = "Per-instance value the material shader reads; does not split the batch" )
        float4 _customData0{};
        PROPERTY( Category = "Rendering", DisplayName = "Custom Data 1", Tooltip = "Per-instance value the material shader reads; does not split the batch" )
        float4 _customData1{};
        /** @brief 정점 애니메이션 시각 오프셋(초)입니다. 저장하지 않습니다(setVertexAnimationPhase). */
        PROPERTY( NoSave )
        float32 _vertexAnimationPhase;
        /** @brief 잠깐 거는 강조(방식 None = 없음)입니다. 저장하지 않습니다. */
        PROPERTY( NoSave )
        InstanceHighlight _highlight;
        /** @brief 실루엣 강조(`setSilhouette`)입니다. `_highlight` 가 None 일 때 그린다. 저장하지 않습니다. */
        PROPERTY( NoSave )
        InstanceHighlight _silhouette;
        PROPERTY( Category = "Rendering", DisplayName = "Appear Seconds", Tooltip = "Dither fade-in time after the mesh finishes loading or teleports in; 0 shows it at once", Min = 0.0, Max = 5.0, Units = s )
        Duration _appear{ Duration::fromMilliseconds( 400 ) };

        /** @brief 투명 큐의 정렬 키입니다(0 = 기본). 저장하지 않습니다. */
        PROPERTY( NoSave )
        uint32 _sortKey;
        PROPERTY( NoSave )
        FadeRamp _fadeRamp; ///< 등장 진행(저장하지 않음). 순간이동은 틱 중에 요청만 남기고 도착 단계가 `beginFadeIn` 한다
        PROPERTY( NoSave )
        InstanceCameraFade _cameraFade; ///< 카메라 가림 값(저장하지 않음, `setCameraFade`)
        /** @brief 등록할 때 받은 레지스트리입니다. 더티 표시는 소유자를 거치지 않고 여기로 바로 갑니다. */
        PrimitiveRegistry* _pPrimitiveRegistry;

        /** @brief 그리는 LOD 단계입니다(0 = 원본, `setLODIndex`). 저장하지 않습니다. 게임 스레드만 쓴다(렌더 수집은 그 프레임의 더티 뒤에 읽는다). */
        PROPERTY( NoSave )
        uint8 _lodIndex;
        // "더티" 비트는 여기 없다. 레지스트리의 원자 플래그 하나가 기준이다. 더티를 이 비트필드에 두면 워커의 더티 쓰기가
        // `_bVisible` 과 같은 바이트를 읽고 고쳐 쓰는 것이라, 이웃 비트를 만지는 스레드와 레이스가 된다.
        /** @brief 그리는지 여부입니다. 저장됩니다(PROPERTY). 숨긴 메시가 Stop, 되돌리기, 씬 다시 열기 뒤에도 숨은 채로 남습니다. */
        PROPERTY( Category = "Rendering", DisplayName = "Visible", Tooltip = "Draw this mesh" )
        uint8 _bVisible : 1;
        PROPERTY( NoSave )
        uint8 _bFirstPersonView : 1; ///< 1인칭 시점인지(저장하지 않음, `setFirstPersonView`) — 게임 스레드만 쓴다
        PROPERTY( NoSave )
        uint8 _bHiddenFromMainView : 1; ///< `setHiddenFromMainView`(저장하지 않음) — 게임 스레드만 쓴다
        PROPERTY( NoSave )
        uint8 _bCastHiddenShadow : 1; ///< 감춘 동안 그림자를 남긴다(`setHiddenFromMainView`, 저장하지 않음)
        PROPERTY( NoSave )
        uint8 _bSkinResultOptional : 1; ///< `setSkinResultOptional`(저장하지 않음) — 게임 스레드만 쓴다
        PROPERTY( Category = "Rendering", DisplayName = "Appear On Teleport", Tooltip = "Dither in again after teleportTo (respawn); off for network corrections and camera cuts" )
        uint8 _bAppearOnTeleport : 1;
        PROPERTY( Category = "Rendering", DisplayName = "Static", Tooltip = "Never moves at runtime; drawn once into the shadow cache of stationary point and spot lights (gv_shadowCache)" )
        uint8 _bStatic : 1;
        PROPERTY( Category = "Rendering", DisplayName = "Render Flags", Tooltip = "Shadow, main pass and capture visibility, render layers and lighting channels of this mesh" )
        PrimitiveRenderFlags _renderFlags{};
    };
} // namespace sw
