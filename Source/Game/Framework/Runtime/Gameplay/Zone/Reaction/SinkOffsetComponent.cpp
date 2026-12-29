/**
 * @file SinkOffsetComponent.cpp
 * @brief 반응 — 속성(기본 `SinkDepth`)만큼 외형을 내립니다. 늪 · 모래의 가라앉음이 이펙트 스택으로 속성을 올리면, 이 컴포넌트가 몸 · 모자 · 장비를 같은 깊이로 내린다.
 * @details 반응은 속성 · 태그만 읽는 작은 컴포넌트다 — 어느 지역이 올렸는지 모른다. 내리는 메시는 다른 메시에 매달리지 않은 메시 전부다(외형 부품은 몸의 자식이 아니라
 *          따로 붙은 메시일 수 있다 — 첫 메시만 내리면 모자가 지면에 남는다. 매달린 것은 부모를 따라 내려가므로 두 번 내리지 않는다). 처음 내릴 때 원래 로컬 자리를 적고,
 *          속성이 0 이 되거나 컴포넌트가 끝날 때 되돌린다(겹쳐 쌓이지 않는다). 캡슐은 지면에 남는다(Jolt 캐릭터는 정적 바닥 아래로 갈 수 없다) —
 *          대신 같은 오브젝트의 캐릭터 컨트롤러 캡슐 키를 깊이만큼 줄여(`CharacterControllerComponent::setHeightReduction`, 언리얼 웅크림과 같다) 빠진 캐릭터를 쏘거나 베는 판정이 깊이를 따른다.
 *          키는 `_capsuleStep` 단위로 바꾼다(가라앉는 동안 프레임마다 캡슐을 다시 짓지 않게). 외형이 다시 조립되어 메시가 바뀌면 원래 자리를 다시 적는다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class SceneComponent;

    /**
     * @class SinkOffsetComponent
     * @brief 속성만큼 외형을 내리는 반응입니다(파일 머리말 참고).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Visual Sink Reaction", Tooltip = "Lowers every root mesh of the object by an ability attribute (SinkDepth): swamps and quicksand sink the whole look" )
    class SW_GAME_API SinkOffsetComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics; ///< 지역 처리(틱 뒤 `ApplyPrePhysics`)가 이번 프레임에 올린 속성을 읽는다 — 물리 뒤 그룹이라 늘 그 뒤다.

        explicit SinkOffsetComponent( GameObject& owner );
        ~SinkOffsetComponent() override = default;

        void onTick( TickContext& context ) override;
        /** @brief 메시를 원래 자리로 되돌립니다(씬 전환 · 컴포넌트 제거에서 표현이 지하에 남지 않게). */
        void onEndPlay() override;

        /** @brief 속성을 읽어 자기 메시를 내립니다(PostPhysics 틱, 이번 프레임 지역 처리 뒤). 자기 오브젝트만 쓰므로 매니저를 받지 않는다. */
        void applySinkDepth();

    private:
        /** @brief 내리는 메시 하나와 원래 자리입니다. */
        struct SunkVisual
        {
            TComponentHandle<MeshComponent> _mesh;
            float3                          _restPosition; ///< `getZeroOriginPosition` — 메시가 루트면 절대 자리다
        };

        /** @brief @p component 위로 메시가 있는지 봅니다(있으면 그 메시를 따라 내려간다). */
        [[nodiscard]] static bool hasMeshAncestor( const SceneComponent& component );
        /** @brief 내린 메시를 원래 자리로 되돌리고 목록을 비웁니다. */
        void restoreVisuals();

    private:
        PROPERTY( Required, Category = "Reaction", DisplayName = "Attribute", Tooltip = "Ability attribute read as the sink depth" )
        hashed_string _attribute{};
        PROPERTY( Category = "Reaction", DisplayName = "Scale", Min = 0.0, Units = m, Tooltip = "Metres lowered per attribute unit" )
        float32 _scale{ 1.0f };
        PROPERTY( Category = "Reaction", DisplayName = "Capsule Step", Min = 0.01, Units = m, Tooltip = "The character capsule shortens by the sink depth in steps of this size (hits follow the sunk body)" )
        float32 _capsuleStep{ 0.1f };

        PROPERTY( Transient )
        vector<SunkVisual> _visualList;
        // 감시 값만 읽는 칸이라 getter 없이 올린다. 저장하지 않는다(다음 틱이 다시 쓴다).
        PROPERTY( Transient, ReadOnly, Watch = "Zone.SinkVisual", Units = m, Tooltip = "Metres the target's look is lowered by its SinkOffsetComponent" )
        float32 _appliedDepth{ 0.0f };
    };

    namespace
    {
        struct SinkOffsetComponentInternal
        {
            /** @brief 자기 오브젝트의 메시를 핸들로 찾습니다. 내리는 메시는 늘 자기 것이라 매니저(남의 오브젝트 찾기, 틱에서는 읽기 전용)를 거치지 않는다. */
            static MeshComponent* findOwnMesh( const GameObject& self, TComponentHandle<MeshComponent> mesh )
            {
                return TypeCastUtil::castTo<MeshComponent>( self.findComponentByID( mesh.getComponentID() ) );
            }
        };
    } // namespace

    SinkOffsetComponent::SinkOffsetComponent( GameObject& owner )
        : Component{ owner }
        , _visualList{}
    {
    }

    void SinkOffsetComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 자기 오브젝트의 속성을 읽고 자기 메시만 옮긴다 — 틱 안에서 해도 된다(예전에는 틱 뒤 큐로 미뤄 지역 처리 뒤에 오기를 바랐지만, 같은 큐 안 순서는 워커 순서였다).
        applySinkDepth();
    }

    void SinkOffsetComponent::onEndPlay()
    {
        restoreVisuals();
        Component::onEndPlay();
    }

    void SinkOffsetComponent::applySinkDepth()
    {
        GameObject&                         owner    = getOwner();
        const AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        const optional<float32>             value    = pAbility != nullptr ? pAbility->getAttributeValue( _attribute ) : nullopt;
        const float32                       depth    = value.has_value() ? MathUtil::max( 0.0f, *value ) * _scale : 0.0f; // 속성이 없는 개체는 가라앉지 않는다
        if ( depth <= 0.0f )
        {
            restoreVisuals();
            return;
        }
        // 처음 내릴 때(또는 외형이 다시 조립돼 메시가 바뀌면) 다른 메시에 매달리지 않은 메시를 모두 고르고 원래 자리를 적는다.
        // 수만 견주면 부품 하나를 다른 부품으로 바꾼 것을 놓쳐 새 부품이 내려가지 않는다.
        size_t rootMeshCount = 0;
        bool   bSame         = true;
        owner.forEachComponentOfType<MeshComponent>( [this, &rootMeshCount, &bSame]( MeshComponent* pMesh )
        {
            if ( hasMeshAncestor( *pMesh ) )
                return;
            bSame = bSame && rootMeshCount < _visualList.size() && _visualList[rootMeshCount]._mesh.getComponentID() == pMesh->getComponentID();
            ++rootMeshCount;
        } );
        if ( bSame == false || rootMeshCount != _visualList.size() )
        {
            restoreVisuals();
            owner.forEachComponentOfType<MeshComponent>( [this]( MeshComponent* pMesh )
            {
                if ( hasMeshAncestor( *pMesh ) == false )
                    _visualList.push_back( SunkVisual{ TComponentHandle<MeshComponent>{ pMesh }, pMesh->getZeroOriginPosition() } );
            } );
        }
        if ( depth == _appliedDepth )
            return; // 같은 깊이로 이미 내렸다(위에서 다시 골랐으면 `restoreVisuals` 가 0 으로 되돌려 여기 오지 않는다) — 틱마다 변환 쓰기 · 컨트롤러 조회를 하지 않는다
        for ( const SunkVisual& visual : _visualList )
        {
            if ( MeshComponent* pMesh = SinkOffsetComponentInternal::findOwnMesh( owner, visual._mesh ) )
                pMesh->setZeroOriginPosition( visual._restPosition - float3{ 0.0f, depth, 0.0f } );
        }
        // 판정 캡슐도 깊이를 따른다 — 단계로 내려 가라앉는 동안 프레임마다 캡슐을 다시 짓지 않는다.
        if ( CharacterControllerComponent* pController = owner.getComponent<CharacterControllerComponent>() )
            pController->setHeightReduction( MathUtil::floor( depth / _capsuleStep ) * _capsuleStep );
        _appliedDepth = depth;
    }

    void SinkOffsetComponent::restoreVisuals()
    {
        GameObject& owner = getOwner();
        for ( const SunkVisual& visual : _visualList )
        {
            MeshComponent* const pMesh = SinkOffsetComponentInternal::findOwnMesh( owner, visual._mesh );
            if ( pMesh != nullptr )
                pMesh->setZeroOriginPosition( visual._restPosition );
        }
        _visualList.clear();
        if ( _appliedDepth > 0.0f )
        {
            if ( CharacterControllerComponent* pController = owner.getComponent<CharacterControllerComponent>() )
                pController->setHeightReduction( 0.0f );
        }
        _appliedDepth = 0.0f;
    }

    bool SinkOffsetComponent::hasMeshAncestor( const SceneComponent& component )
    {
        for ( const SceneComponent* pParent = component.getParent(); pParent != nullptr; pParent = pParent->getParent() )
        {
            if ( TypeCastUtil::isA<MeshComponent>( pParent ) )
                return true;
        }
        return false;
    }
} // namespace sw

#include "SinkOffsetComponent.cpp.gen.inl"
