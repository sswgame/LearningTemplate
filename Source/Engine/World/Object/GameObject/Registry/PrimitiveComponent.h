/**
 * @file PrimitiveComponent.h
 * @brief 프리미티브 레지스트리가 아는 유일한 타입 둘입니다. 코어가 기능 컴포넌트를 모르고도 그릴 것을 등록받게 하는 데이터 슬롯입니다.
 *
 * [왜 기반 타입인가]
 * 레지스트리는 등록 · 해제 · 더티 표시에 번호 하나와 트랜스폼 칸만 씁니다. 그것만 코어에 두면 레지스트리가 메시 헤더를 include 할
 * 이유가 없어집니다(`Object/Component/3D` 는 그래픽스를 알고, 코어가 그것을 include 하면 코어 → 기능 화살표가 생깁니다).
 * 가상 함수를 더하지 않습니다. 트랜스폼 전파가 레지스트리에 더티를 알리는 핫 패스는 지금처럼 슬롯 번호로 가고, 간접 호출이 없습니다
 * (`SceneTransformPage::_arrPrimitiveIndex`). 메시를 읽어야 하는 곳(`GPUSceneBuilder`)은 레지스트리가 내주는 `MeshComponent*` 칸을 그대로 씁니다(`PrimitiveRegistry::getAll`).
 *
 * [불변식: 들어오는 것은 메시 계열뿐]
 * 두 기반의 생성자는 private 이고 friend 는 `MeshComponent` 와 `MeshInstanceBatch` 하나씩입니다. 그래서 실제 타입은 그 둘(과 그 파생)뿐이고,
 * 메시 칸과 배치 항목은 등록할 때 받은 실제 형식(`PrimitiveRegistry::MeshSlot` · `BatchSlot`)으로 들려 읽는 쪽에 캐스트가 없습니다.
 * 다른 그릴 것을 더하려면 이 friend 를 바꾸고 레지스트리가 그 형식을 들 칸을 함께 정해야 합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class MeshComponent;
    class MeshInstanceBatch;
    class PrimitiveRegistry;

    /**
     * @brief 그릴 것 하나가 어느 패스 · 렌더 레이어에서 보이고 어느 조명 채널의 빛을 받는지입니다(언리얼 UPrimitiveComponent 의 CastShadow · bRenderInMainPass · bHiddenInSceneCapture · LightingChannels,
     *        유니티 Renderer 의 ShadowCastingMode · renderingLayerMask).
     * @details 레지스트리에 드는 두 길(메시 컴포넌트, 인스턴스 배치)이 같은 형식을 들고, 빌더는 두 길 모두 이 값으로 `GPUInstance::_instanceFlags` 를 만든다.
     *          배치는 주인을 정할 때 이 값을 함께 받는다(`MeshInstanceBatch::setOwnerComponent`). 배치를 드는 컴포넌트가 이 값을 빠뜨리면 컴파일이 멈춘다.
     *          메인 패스를 끄고 그림자를 켜면 그림자만 드리운다(유니티 ShadowsOnly).
     *          렌더 레이어는 카메라 쪽 거르기이고 조명 채널은 빛 쪽 거르기라 칸이 따로다(언리얼 · 유니티 HDRP 도 나눈다). 카메라 레이어 4 이상에 둔 물체도 채널 0 의 빛을 받는다.
     */
    REFLECT()
    struct SW_API PrimitiveRenderFlags
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Draw into shadow maps" )
        bool _bCastShadow{ true };
        PROPERTY( Tooltip = "Draw in scene views; off with Cast Shadow on draws only the shadow" )
        bool _bRenderInMainPass{ true };
        PROPERTY( Tooltip = "Draw in render texture views (CCTV, mirrors)" )
        bool _bRenderInCapture{ true };
        /** @brief 든 렌더 레이어입니다(비트 n = 레이어 n, 기본은 레이어 0). 카메라의 `CameraRenderOutput::_renderLayerMask` 와 겹치는 뷰에서만 그린다. */
        PROPERTY( Tooltip = "Render layers (bit n = layer n, layers 0..23); drawn only in views whose camera sees one of them" )
        uint32 _renderLayerMask{ 1u };
        /**
         * @brief 받는 조명 채널입니다(비트 n = 채널 n, 채널 0..3, 기본은 채널 0). 빛의 `LightComponent::_lightingChannels` 와 겹치는 빛만 이것을 비추고, 그 빛의 그림자에만 드리운다.
         * @details 넷인 까닭은 디퍼드 G버퍼가 받는 쪽 비트를 넷만 싣기 때문이다(언리얼 LightingChannels 는 셋). 넘는 비트는 빌더가 오류를 남기고 버린다(`GPUSceneBuilder::makeInstanceFlags`).
         */
        PROPERTY( Tooltip = "Lighting channels (bit n = channel n, channels 0..3); lit and shadowed only by lights whose channels overlap" )
        uint32 _lightingChannels{ 1u };

        bool operator==( const PrimitiveRenderFlags& other ) const
        {
            return _bCastShadow == other._bCastShadow && _bRenderInMainPass == other._bRenderInMainPass && _bRenderInCapture == other._bRenderInCapture &&
                   _renderLayerMask == other._renderLayerMask && _lightingChannels == other._lightingChannels;
        }
        bool operator!=( const PrimitiveRenderFlags& other ) const { return ( *this == other ) == false; }
    };

    /**
     * @class PrimitiveComponent
     * @brief 레지스트리에 하나의 프리미티브 번호로 들어가는 씬 컴포넌트입니다. 번호 하나만 가집니다.
     * @details 언리얼의 `UPrimitiveComponent` 자리이지만 렌더 상태는 없습니다. 렌더 상태는 파생 타입(`MeshComponent`)이 가집니다.
     *          패스 · 레이어 값은 배치를 드는 컴포넌트(지형 · 식생 · 물 · 인스턴스 메시)와 같은 형식(`PrimitiveRenderFlags`)입니다.
     */
    REFLECT( Abstract, Category = "Rendering 3D", DisplayName = "Scene Primitive", Tooltip = "Registry slot of a drawable scene component" )
    class SW_API PrimitiveComponent : public SceneComponent
    {
        /// 번호를 적는 유일한 주체입니다.
        friend class PrimitiveRegistry;
        /// 생성할 수 있는 유일한 타입입니다(파일 머리 "불변식").
        friend class MeshComponent;

    public:
        REFLECT_BODY();

        /** @brief 등록되지 않은 프리미티브의 번호입니다. */
        static constexpr uint32 kInvalidPrimitiveIndex = constant::invalid_index::kUint32;

        /** @brief 기본 소멸자입니다. */
        ~PrimitiveComponent() override = default;

        /** @brief 레지스트리 번호입니다(읽기 전용 — 적는 것은 `PrimitiveRegistry` 뿐). 등록되지 않았으면 kInvalidPrimitiveIndex 입니다. GPUScene 인스턴스 칸을 찾는 마커 투영이 읽습니다. */
        uint32 getPrimitiveIndex() const { return _primitiveIndex; }

        /**
         * @brief 오브젝트의 렌더 경계 구입니다 — 활성 프리미티브마다의 경계 구(`getWorldBounds`, GPU 컬링이 쓰는 그 구)를 모두 덮는 구입니다. 프리미티브가 없으면 false 입니다.
         * @details 언리얼 `AActor::GetComponentsBoundingBox`(렌더 컴포넌트만), 유니티 `Renderer.bounds` 를 오브젝트에 모은 자리다. 추가 뷰 보임 판정이 쓴다.
         */
        [[nodiscard]] static bool computeObjectRenderBounds( const GameObject& object, float3& outCenter, float32& outRadius );

    private:
        /** @brief 등록되지 않은 상태로 만듭니다. `MeshComponent` 만 부릅니다. */
        explicit PrimitiveComponent( GameObject& owner );

        /** @brief 레지스트리 번호를 적고, 트랜스폼 칸에도 같은 번호를 적습니다. 틱 뒤 적용 · 플러시는 이 번호로 레지스트리에 바로 더티를 찍습니다. */
        void setPrimitiveIndex( uint32 index );

    private:
        /** @brief 레지스트리 번호입니다. 등록되지 않았으면 kInvalidPrimitiveIndex 입니다. */
        PROPERTY( Transient )
        uint32 _primitiveIndex;
    };
} // namespace sw

namespace sw
{
    /**
     * @class PrimitiveBatch
     * @brief 씬 컴포넌트 없이 항목 N 개를 프리미티브 번호 N 개로 등록하는 배치의 기반입니다. 레지스트리 포인터와 항목 수만 가집니다.
     * @details 항목 수는 만들 때 정해집니다. 소멸자가 등록되어 있으면 레지스트리에서 빠지므로 파생 타입은 따로 풀지 않습니다.
     *          소멸자는 가상이 아니고 protected 입니다. 기반 포인터로 지우는 일이 없게 합니다.
     */
    class SW_API PrimitiveBatch
    {
        /// 등록 상태를 적는 유일한 주체입니다.
        friend class PrimitiveRegistry;
        /// 생성할 수 있는 유일한 타입입니다(파일 머리 "불변식").
        friend class MeshInstanceBatch;

    public:
        PrimitiveBatch( const PrimitiveBatch& )            = delete;
        PrimitiveBatch& operator=( const PrimitiveBatch& ) = delete;

        /** @brief 항목 수입니다. */
        uint32 getCount() const { return _entryCount; }
        /** @brief 레지스트리에 들어 있으면 true 입니다. */
        bool isRegistered() const { return _pRegistry != nullptr; }
        /**
         * @brief 레지스트리의 인스턴스 항목 목록에서 첫 항목의 자리입니다. 등록된 동안만 뜻이 있다(`isRegistered`).
         * @details 프리미티브 번호는 메시 컴포넌트 수 + 이 자리 + 항목 번호다. GPU 가 항목 값을 쓰는 배치(`ProcessorKind::GPU`)의 인스턴스 칸을 빌더가 찾을 때 쓴다.
         */
        uint32 getFirstEntrySlot() const { return _firstEntry; }

    protected:
        /** @brief 등록되어 있으면 레지스트리에서 빠집니다(`unregisterBatch`). */
        ~PrimitiveBatch();

        /**
         * @brief 등록되어 있으면 레지스트리에서 뺍니다. 여러 번 불러도 됩니다.
         * @details 파생 타입은 소멸자 맨 앞에서 부릅니다. 기반 소멸자는 파생 멤버(항목 목록)가 사라진 뒤에 돌므로, 그때까지 레지스트리에
         *          남아 있으면 그 사이에 항목을 읽는 쪽이 사라진 메모리를 봅니다.
         */
        void unregisterBatch();

        /** @brief 항목 하나를 레지스트리에 더티로 알립니다. 등록 전이면 아무것도 하지 않습니다. */
        void markEntryDirty( uint32 index );

    private:
        /** @brief 항목 @p entryCount 개로, 등록되지 않은 상태로 만듭니다. `MeshInstanceBatch` 만 부릅니다. */
        explicit PrimitiveBatch( uint32 entryCount );

    private:
        PrimitiveRegistry* _pRegistry;  ///< 등록된 레지스트리. 레지스트리가 먼저 사라지면 레지스트리가 비웁니다
        uint32             _firstEntry; ///< 레지스트리의 인스턴스 항목 목록에서 첫 항목 자리. 레지스트리가 적습니다
        uint32             _entryCount; ///< 항목 수. 만들 때 정해집니다
    };
} // namespace sw
