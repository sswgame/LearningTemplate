/**
 * @file GrabberComponent.h
 * @brief 집기, 던지기, 붙이기입니다. 물리 백엔드를 모르는 인터페이스(`IGrabPhysics`)와 그것을 쓰는 컴포넌트를 담습니다.
 * @details 게임이 `IGrabPhysics` 를 게임 서비스로 등록하면 그것을 쓰고, 없으면 강체 백엔드(`RigidBodyGrabPhysics`)를 쓴다. 이 백엔드는 대상을 쥔 쪽 씬 컴포넌트에 붙이고 강체를 키네마틱으로 손에 묶으며,
 *          놓을 때 분리해 집기 전의 종류로 되돌리고 동적이면 속도를 준다. 강체가 없는 대상은 속도를 받을 몸이 없어 놓은 자리에 남는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Physics/PhysicsBodyType.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct GameObjectUnloadInfo;

    /** @brief 집기 백엔드 인터페이스입니다. 게임 스레드의 틱 밖에서 불리며, 컴포넌트가 호출을 틱 뒤로 미룹니다. */
    class IGrabPhysics
    {
    public:
        IGrabPhysics()          = default;
        virtual ~IGrabPhysics() = default;

        IGrabPhysics( const IGrabPhysics& )            = default;
        IGrabPhysics& operator=( const IGrabPhysics& ) = default;

        /** @brief @p target 을 @p holder 의 @p localOffset 위치에 붙입니다. 붙였으면 true 입니다. */
        [[nodiscard]] virtual bool attach( GameObject& holder, GameObject& target, const float3& localOffset ) = 0;
        /** @brief 붙인 것을 풀고 @p velocity(월드, m/s)로 놓습니다. 0 이면 그냥 떨어뜨립니다. 강체는 집기 전의 종류 @p bodyType 으로 돌아갑니다. */
        virtual void release( GameObject& holder, GameObject& target, const float3& velocity, PhysicsBodyType bodyType ) = 0;
    };
} // namespace sw

namespace sw
{
    /**
     * @class RigidBodyGrabPhysics
     * @brief 대상을 쥔 쪽 씬 컴포넌트에 월드 위치를 유지한 채 붙이고, 강체는 키네마틱으로 둡니다(트랜스폼을 따르며, 밀린 것이 속도를 받음). 놓을 때 분리하고 집기 전의 종류로 되돌리며(유니티 XRI `wasKinematic` 자리)
     *        동적이면 속도를 줍니다. 3D 강체와 2D 강체를 모두 지원하고, 강체가 없는 대상은 놓은 자리에 남습니다. 서비스가 없을 때 `GrabberComponent` 가 쓰는 기본 백엔드입니다.
     */
    class SW_GAME_API RigidBodyGrabPhysics final : public IGrabPhysics
    {
    public:
        [[nodiscard]] bool attach( GameObject& holder, GameObject& target, const float3& localOffset ) override;
        void               release( GameObject& holder, GameObject& target, const float3& velocity, PhysicsBodyType bodyType ) override;
    };
} // namespace sw

namespace sw
{
    /**
     * @class GrabberComponent
     * @brief 하나를 집어 들고(`grab`) 던지거나(`throwHeld`) 내려놓습니다(`dropHeld`). 소켓에 붙이기(무기를 등에 메기)는 `grab` 에 그 소켓의 위치를 오프셋으로 줍니다.
     * @details 쥔 대상은 핸들로 저장한다(`_held`). 백엔드는 게임 서비스 `IGrabPhysics` 를 쓰고, 없으면 `RigidBodyGrabPhysics` 를 쓴다.
     *          입력: 같은 오브젝트가 폰이면 의도 버튼 `_grabButton` 이 발동할 때 집기 · 놓기를 번갈아 한다(`MountInteractionComponent` 와 같은 길 — 입력 맵은 읽지 않고
     *          폰의 의도만, 일은 틱 뒤). 집을 것은 태그 `_grabbableTags` 를 가진 것 중 `_reach` 안의 가장 가까운 것이고, 놓을 때는 앞(+Z)으로 `_throwSpeed` 만큼 던진다(0 이면 내려놓기).
     *          하프라이프 2 · 유니티 Starter Assets 의 "한 키로 들고 다시 눌러 놓기" 와 같다. 버튼이 비면 입력을 듣지 않는다(코드 · 개발 명령만).
     *          넷: 버튼의 집기 · 놓기(`toggleGrab`)는 서버(또는 혼자 하는) 월드만 정한다. 쥔 상태 `_held` 는 그 월드에만 있는 Local 이다 — 핸들은 만든 매니저 안에서만 뜻이 있고
     *          (`GameObjectHandle`), 복제는 게임이 상태 구조체로 등록한 것만 간다(`GameInstance::onRegisterReplicatedTypes`).
     *          shortcut: 접속한 클라이언트는 집지 못하고, 서버도 그 접속의 폰에 이 컴포넌트가 있어야 집는다, 게임이 서버 폰에 달고 쥔 관계를 넷 오브젝트 번호로 싣게 되면 올린다.
     */
    REFLECT( Category = "Interaction", DisplayName = "Grabber", Tooltip = "Grab, carry, throw or attach one object through the grab physics interface" )
    class SW_GAME_API GrabberComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( GrabberComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        GrabberComponent();
        ~GrabberComponent() override = default;

        /** @brief 폰의 의도 버튼 번호를 찾고 PrePhysics 에서 틱합니다(버튼이 있을 때). */
        void onBeginPlay() override;
        /** @brief 쥔 것을 내려놓습니다 — 든 쪽이 사라져도 대상은 남고(물리로 돌아간다) 손과 함께 지워지지 않는다. */
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 집습니다. 이미 쥐고 있거나, 남이 쥐고 있거나, 자기 자신이면 false 입니다. 게임 스레드에서 부릅니다. */
        [[nodiscard]] bool grab( GameObject& target );
        /** @brief 든 것을 @p velocity 로 던집니다. 든 것이 없으면 false 입니다. */
        FUNCTION( Category = "Grab", Exec )
        bool throwHeld( const float3& velocity );
        /** @brief 든 것을 내려놓습니다. */
        bool dropHeld() { return throwHeld( float3{} ); }
        /** @brief 입력 한 번입니다. 들고 있으면 앞으로 `_throwSpeed` 로 놓고, 아니면 `_reach` 안의 가장 가까운 `_grabbableTags` 대상을 집습니다. 무엇을 했으면 true 입니다. 접속한 클라이언트 월드에서는 아무것도 하지 않고 false 입니다. 게임 스레드, 틱 밖. */
        bool toggleGrab();
        /** @brief `_reach` 안에서 `_grabbableTags` 를 가진 가장 가까운 오브젝트입니다(자기 자신 제외). 없으면 nullptr 입니다. */
        GameObject* findNearestGrabbable();

        GameObjectHandle getHeld() const { return _held; }
        /** @brief 살아 있는 것을 들고 있으면 true 입니다(들고 있던 것이 지워졌으면 빈손이다). */
        bool isHolding() const { return findHeld() != nullptr; }
        /** @brief 살아 있는 든 것의 이름입니다. 빈손이면 `none` 입니다. */
        FUNCTION( Watch = "Grab.Held", Tooltip = "Name of the object the target's GrabberComponent holds; none when it holds nothing" )
        string describeHeld() const;
        void   setHoldOffset( const float3& offset ) { _holdOffset = offset; }
        /** @brief @p object 를 쥔 집는 쪽입니다. 아무도 쥐지 않았으면 nullptr 입니다(집는 쪽 목록 — 씬을 훑지 않는다). */
        [[nodiscard]] static const GrabberComponent* findHolderOf( const GameObject& object );

    protected:
        /** @brief 이 오브젝트가 셀 · 레이어와 함께 내려가는 알림을 구독합니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 쥔 것을 색인에서 뺍니다(쥔 값은 저장 상태라 그대로 둔다 — 다시 등록해 시작하면 색인에 다시 심는다). */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        IGrabPhysics& getBackend();
        /** @brief 쥔 칸(`_held`)을 바꾸는 유일한 길입니다. 쥔 것 쪽 역색인(`OccupantIndex` 의 `Hold`)을 함께 고칩니다. */
        void setHeld( GameObjectHandle held );
        /** @brief 살아 있는 든 것입니다. 없으면 nullptr 입니다. */
        const GameObject* findHeld() const;
        /** @brief 쥔 @p held 가 손과 함께 지워지지 않게 하고 그것이 내려가는 알림을 듣습니다. */
        void watchHeld( GameObject& held );
        /** @brief 쥔 쪽과 쥔 것 가운데 한쪽만 셀 · 레이어와 함께 내려갑니다 — 상태를 뜨기 전에 놓습니다(`GameObjectEvents::_unloading`). */
        void handleUnloading( const GameObjectUnloadInfo& info );

    private:
        PROPERTY( Transient )
        GameObjectHandle _indexSource{}; ///< 색인에 적는 이 집는 쪽의 오브젝트 핸들(`onRegister` 가 받는다 — `onUnregister` 때는 소유자가 이미 끊겼을 수 있다)
        PROPERTY( Category = "Grab", DisplayName = "Hold Offset", Tooltip = "Where the held object sits, in this object's space", Units = m )
        float3 _holdOffset{ 0.0f, 1.0f, 0.6f };
        PROPERTY( Category = "Grab", DisplayName = "Held", Tooltip = "Object held now (runtime)" )
        GameObjectHandle _held{};
        PROPERTY( RuntimeState )
        PhysicsBodyType _heldBodyType{ PhysicsBodyType::Dynamic }; ///< 집기 전의 강체 종류. 쥔 채 저장 · 되살아난 뒤 놓아도 그 종류로 돌아간다
        PROPERTY( Category = "Input", DisplayName = "Grab Button", Tooltip = "Pawn intent button that picks up or puts down (empty: no input, code and dev commands only)" )
        hashed_string _grabButton{};
        PROPERTY( Category = "Input", DisplayName = "Grabbable Tags", Tooltip = "Only objects with these tags are picked up by the button" )
        TagContainer _grabbableTags{};
        PROPERTY( Category = "Input", DisplayName = "Reach", Min = 0.0, Tooltip = "Farthest object the button picks up", Units = m )
        float32 _reach{ 1.5f };
        PROPERTY( Category = "Input", DisplayName = "Throw Speed", Min = 0.0, Tooltip = "Forward speed given when the button lets go (0: put down)", Units = "m/s" )
        float32 _throwSpeed{ 0.0f };

        PROPERTY( Transient )
        RigidBodyGrabPhysics _fallback;
        PROPERTY( Transient )
        optional<int32> _grabIndex; ///< `_grabButton` 의 폰 버튼 번호(없으면 비어 있다)
        PROPERTY( Transient )
        vector<GameObject*> _listTagged;             ///< 후보 버퍼(태그 색인 결과)
        Subscription        _unloadSubscription;     ///< 이 오브젝트가 내려가는 알림(`handleUnloading`)
        Subscription        _heldUnloadSubscription; ///< 쥔 것이 내려가는 알림(`handleUnloading`)
    };
} // namespace sw
