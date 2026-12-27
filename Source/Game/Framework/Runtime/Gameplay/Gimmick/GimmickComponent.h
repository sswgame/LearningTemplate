/**
 * @file GimmickComponent.h
 * @brief 씬과 프리팹에 저장되는 기믹입니다. 노드와 배선 목록(PROPERTY)으로 `Gimmick` 을 만들고, 트리거 값을 오브젝트에서 읽고, 액추에이터를 오브젝트에 적용합니다.
 * @details 노드마다 대상 오브젝트(`_listNodeTarget`, 비어 있으면 이 컴포넌트의 소유자)를 핸들로 가리킨다. 저장된 참조는 이름이 아니라 id 이므로 씬과 프리팹을 로드할 때
 *          그 id 를 이번 실행의 오브젝트로 옮긴다. 로드(`onPostLoad`)에서 정의를 검증하고, 알 수 없는 종류, 노드, 포트, 매개변수는 오류로 남긴다. 오류가 있으면 회로는 돌지 않는다.
 *
 *          트리거 노드가 읽는 값은 다음과 같다. Volume 은 대상의 `GimmickTriggerComponent` 에 겹친 수, PressurePlate 는 겹친 무게, Damage 와 Interaction 은 쌓인 피해와 사용 횟수이다.
 *          Signal 은 신호이고, Laser 는 대상 위치에서 `direction`(대상 회전 적용) × `range` 광선이 막혔는지 여부(`ScenePhysicsRaycastQuery`)이며, Proximity 는 `tag` 를 가진 가장 가까운
 *          오브젝트까지의 거리이다(`planar` 이면 Z 를 뺀 2D 거리). 액추에이터는 다음과 같이 동작한다. Door, Elevator, Rotator 는 플레이 시작 시점의 로컬 자세(`_listRestPose`)에 값을 더한다.
 *          Mover 는 대상(없으면 소유자)의 `SplineComponent` 월드 곡선 위의 위치를 월드 위치로 쓴다. Light 는 `LightComponent` 의 세기를, Enable 은 오브젝트의 켜기와 끄기를 바꾼다.
 *          Spawner 는 프리팹을 스폰하고, Sound 는 `GameSound` 를 재생하며, Hazard 는 켜져 있는 동안 대상 트리거에 겹친 것들에게 피해를 준다(맞음 길과 그쪽 트리거의 Damage).
 *          Flag 는 씬의 열린 월드 플래그(`IGameFlagsOwner`, 판 상태)를 On 출력에 맞춘다(`GimmickFlagBinding` — 던전 · 순서 퍼즐과 같은 규칙).
 *          모두 2D(XY 평면)와 3D 에서 같게 동작한다. 위치, 회전, 축은 데이터의 벡터를 그대로 쓴다.
 *
 *          고정 스텝으로 돈다(`_stepTime`). 스텝을 실행한 틱마다 회로 상태를 `_state`(PROPERTY, `GimmickState`)에 써 두므로, 레벨 세이브와 핫 리로드와 플레이 복원이
 *          그 상태에서 이어진다(자기 기술형 A). 체크포인트는 `captureCheckpoint` 와 `restoreCheckpoint` 로, 처음 상태로의 복귀는 `resetCircuit` 으로 한다.
 *          체크포인트(`_checkpoint`)도 `_state` 처럼 런타임 상태 칸이라 키 · 세이브를 넘는다. 롤백 · 넷 스냅샷은 `GimmickStateSnapshot` 이 스키마 결합형으로 싣는다.
 *
 *          저장 상태를 회로에 적용하는 경로는 `applySavedState` 하나다(로드, 플레이 시작, 체크포인트). 상태는 노드 id 로 짝짓고(`Gimmick::loadState`),
 *          노드가 늘거나 준 것은 경고 뒤 이어 가며, 같은 id 인데 종류나 상태 버전이 바뀐 노드가 있으면 오류를 남기고 회로를 돌리지 않는다. 조용히 처음 상태로 바꾸지 않는다.
 *          씬 · 프리팹 저작 저장에도 이 런타임 상태가 들어갈 수 있다(지금 저장 문맥이 레벨 세이브와 같다). 저작 저장에서 빼는 표시는 옛 `C-53` 다(GimmickState).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/GraphCommentBox.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeDesc.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 액추에이터 대상의 쉬는 자세입니다. 플레이를 처음 시작할 때 한 번 기록해 저장합니다. 그래서 핫 리로드나 세이브 로드를 해도 움직이던 위치를 쉬는 자세로 착각하지 않습니다. */
    REFLECT()
    struct SW_GAME_API GimmickRestPose
    {
        REFLECT_BODY();

        // 칸마다 상태 역할을 단다 — 상태 직렬화(스냅숏 · 리플레이 키)는 구조체 안에서도 상태 칸만 싣는다. 빠지면 되살린 기믹이 움직이던 자리를 쉬는 자세로 다시 잡아 대상이 한 걸음씩 앞섰다.
        PROPERTY( RuntimeState, Units = m )
        float3 _position{}; ///< `getZeroOriginPosition` — 루트면 절대 자리다(월드 원점을 옮겨도 쉬는 자리가 그대로)
        PROPERTY( RuntimeState, Units = rad )
        float3 _rotation{};
        PROPERTY( RuntimeState )
        float32 _intensity{ 1.0f };
        PROPERTY( RuntimeState )
        bool _bCaptured{ false };
    };

    /**
     * @class GimmickSpawnedComponent
     * @brief Spawner 노드가 세운 오브젝트의 표지입니다. 세운 기믹의 오브젝트와 노드 id 를 들고, 기믹이 제 Spawner 의 살아 있는 수를 이 표지로 셉니다(`GimmickComponent::countLiveSpawns`).
     * @details 연결을 세운 오브젝트 쪽에 둔다. 기믹은 상태 바이트 뿌리라 상태 칸에 핸들을 싣지 못하고(`Component::kStateBytesRoot`), 이 표지의 칸은 오브젝트 상태가 날라
     *          세이브 · 리플레이 키 · 되감기로 오브젝트가 되살아나면 연결도 함께 돌아온다(핸들은 `ObjectStateBatch` 가 다시 잇는다).
     *          소스 엔진 `npc_maker` 가 낳은 NPC 에 주인을 적어 `MaxLiveChildren` 을 세는 자리다.
     */
    REFLECT( HideInMenu, Category = "Gimmick", DisplayName = "Gimmick Spawned", Tooltip = "Marks an object a gimmick Spawner node spawned; the spawner counts its live spawns by this" )
    class SW_GAME_API GimmickSpawnedComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( GimmickSpawnedComponent );

        /** @brief 칸은 세울 때 한 번 적고 틱 중에 바뀌지 않습니다 — 기믹이 병렬 틱에서 읽는다. */
        static constexpr bool kTickReadSafe = true;

        explicit GimmickSpawnedComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        /** @brief @p spawned 에 표지를 달아 기믹 오브젝트 @p spawner 의 노드 @p node 가 세운 것으로 적습니다(틱 밖). */
        static void mark( GameObject& spawned, GameObjectHandle spawner, const hashed_string& node );
        /** @brief 기믹 오브젝트 @p spawner 의 노드 @p node 가 세운 오브젝트이면 true 입니다. */
        bool isSpawnedBy( GameObjectHandle spawner, const hashed_string& node ) const { return _spawner == spawner && _node == node; }

    private:
        PROPERTY( RuntimeState, HideInInspector )
        GameObjectHandle _spawner{}; ///< 세운 기믹의 오브젝트
        PROPERTY( RuntimeState, HideInInspector )
        hashed_string _node{}; ///< 세운 Spawner 노드의 id. 번호가 아니라 id 라 회로를 고쳐 노드 순서가 바뀌어도 제 노드의 수로 남는다
    };

    /**
     * @class GimmickComponent
     * @brief 기믹 하나를 씬에 둡니다. 레벨 하나에 여러 개를 둘 수 있고(퍼즐마다), 프리팹 안에 넣으면 그 프리팹의 장치가 됩니다(점프대, 문).
     */
    REFLECT( Category = "Gimmick", DisplayName = "Gimmick", Tooltip = "Triggers, operators and actuators wired in data; fixed-step and deterministic" )
    class SW_GAME_API GimmickComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( GimmickComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;
        /** @brief 회로 상태 · 쉬는 자세 · 체크포인트(상태 칸)를 코덱 상태로도 싣는다(`StateIO::reflected`). 받은 기믹은 시작에서 그 값을 열고 작동기를 다시 적용하지 않는다. */
        static constexpr bool kStateBytesRoot = true;

        explicit GimmickComponent( GameObject& owner );
        ~GimmickComponent() override = default;

        void onPostLoad() override;
        /** @brief 압력판 무게 프레임 시스템(`GimmickPlateSystem`)을 붙입니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 마지막 기믹이면 압력판 무게 프레임 시스템을 뗍니다. */
        void onUnregister( GameObjectManager& manager ) override;
        void onBeginPlay() override;
        void onEndPlay() override;
        SW_DECLARE_STATE_IO_OR_REVERT();
        /** @brief 받은 상태는 `onBeginPlay` 가 노드를 연결하기 전에 연다. 연 결과로 시작의 작동기 적용을 새 판에서만 한다. */
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 받은 회로 상태를 회로에 입힙니다(`applySavedState`). 시작에서 연 것이면 노드 연결 전이라 작동기는 돌지 않는다(`onPostLoad` 와 같은 길). */
        void onStateApplied( bool bRestored ) override;
        void onTick( TickContext& context ) override;
        void onPropertyChanged( PropertyName propertyName ) override;

        /** @brief 노드를 추가합니다. 코드로 만드는 회로와 테스트에 씁니다. @p target 이 비어 있으면 소유자입니다. 다음 `rebuild` 부터 반영됩니다. */
        void addNode( const hashed_string& id, const hashed_string& type, string_view params, GameObjectHandle target = GameObjectHandle{} );
        /** @brief 배선을 추가합니다("node.Output", "node.Input"). */
        void addWire( string_view from, string_view to, bool bInvert = false );
        void clearCircuit();

        /** @brief 저장된 목록으로 정의를 만듭니다. 매개변수 문자열이 깨졌으면 그 이유를 @p context 에 적습니다. */
        void makeDef( GimmickDef& outDef, ValidationContext& context ) const;
        /** @brief 정의를 다시 검증하고 회로를 만든 뒤 오류를 로그로 냅니다. 회로를 만들었으면 true 입니다. 회로 상태는 처음으로 돌아갑니다. */
        bool rebuild();
        /** @brief 트리거를 읽고, 한 스텝 진행하고, 액추에이터를 적용합니다. 테스트와 일시정지 중 한 스텝 진행에 씁니다. */
        void stepOnce();
        /** @brief 압력판 노드가 있는 회로면 겹친 무게 사본을 받습니다(`GimmickPlateSystem` 이 매 프레임 틱 뒤 게임 스레드에서 부른다). 스텝이 없는 틱에도 받아 사본이 한 프레임 넘게 묵지 않는다. */
        void applyPlateWeights( GameObjectManager& manager );

        /** @brief 지금 상태를 체크포인트로 저장합니다. */
        void captureCheckpoint();
        /**
         * @brief 저장해 둔 체크포인트로 돌아갑니다. 잡은 체크포인트가 없으면(잡기 전이거나 `resetCircuit`) 처음 상태로 돌아갑니다. 액추에이터 자세도 그 상태로 다시 적용합니다.
         * @details 체크포인트를 잡은 뒤 회로를 고쳐 다시 만들었으면 `applySavedState` 의 규칙을 따른다. 종류가 바뀐 노드가 있으면 오류로 멈춘다.
         */
        void restoreCheckpoint();
        /** @brief 만든 직후 상태로 되돌립니다. */
        void resetCircuit();
        /**
         * @brief 같은 빌드 · 같은 회로가 만든 상태(롤백 저장, 다른 기계에서 온 넷 스냅샷)로 되돌리고 액추에이터 자세를 다시 적용합니다.
         * @param checkpoint 저장 쪽이 잡아 둔 체크포인트(`getCheckpoint`, 비었으면 잡은 것이 없다). 되돌린 뒤 `restoreCheckpoint` 가 기록과 같은 자리로 간다.
         * @return 회로가 없거나 상태가 이 회로와 정확히 맞지 않으면(`GimmickStateMatch::Exact` 가 아니면) 아무것도 바꾸지 않고 false 입니다. 그 의미는 부르는 쪽이 정합니다.
         */
        [[nodiscard]] bool restoreState( const GimmickState& state, const GimmickState& checkpoint );

        const Gimmick& getCircuit() const { return _circuit; }
        Gimmick&       getCircuit() { return _circuit; }
        /** @brief 지난 `rebuild` · 노드 연결 · 저장 상태 적용의 문제입니다. 노드의 문제는 출처 id 가 그 노드 id 의 해시입니다(`Gimmick::populate`). */
        const vector<ValidationIssue>& getIssues() const { return _issues.getIssues(); }
        const GimmickState&            getState() const { return _state; }
        const GimmickState&            getCheckpoint() const { return _checkpoint; }
        optional<int32>                findNode( const hashed_string& id ) const { return _circuit.findNode( id ); }
        /**
         * @brief 저장 목록(노드 · 대상 · 배선 · 주석)의 판입니다. 만들 때와 목록을 바꿀 수 있는 자리(`rebuild` — 읽기 · 속성 알림이 지난다, `addNode` · `addWire` · `clearCircuit`)마다 새 토큰을 받는다.
         * @details 판은 번호가 아니라 `IdentityToken` 이다 — 비교하는 쪽이 토큰을 들고 있으니 되돌리기 · 다시 하기(`ObjectStateSerializer::restore`)가 새로 만든 컴포넌트의 판이 옛 판과 같아 보이지 않고,
         *          프로세스 번호 발급기(가변 정적)도 없다. 기믹 그래프 창이 프레임마다 목록을 직렬화해 대조하는 대신 이 판을 본다.
         */
        const IdentityToken& getContentRevision() const { return _contentRevision; }

    private:
        /** @brief 노드가 트리거로서 무엇을 읽고, 액추에이터로서 무엇을 적용하는지 나타냅니다. 종류 이름으로 정하며, 게임이 추가한 종류는 None 입니다. */
        ENUM()
        enum class Binding : uint8
        {
            None = 0,
            Volume,
            PressurePlate,
            Laser,
            Proximity,
            Damage,
            Interaction,
            Signal,
            Door,
            Mover,
            Elevator,
            Rotator,
            Spawner,
            Hazard,
            Light,
            Sound,
            Enable,
        };

        /** @brief 바인딩 하나가 읽는 매개변수 수의 상한입니다. */
        static constexpr uint32 kMaxBoundParam = 2;

        /** @brief 종류 이름 하나의 바인딩과 그 바인딩이 읽는 매개변수 이름(빈 칸은 nullptr), 작동기가 읽는 출력 이름(없으면 nullptr)입니다. */
        struct BindingInfo
        {
            const utf8* _pType;
            Binding     _binding;
            const utf8* _arrParamName[kMaxBoundParam];
            const utf8* _pOutput;
            bool        _bPulse; ///< 출력이 켜진 스텝마다 한 번씩 도는 펄스 작동기(`recordPulse`). 아니면 틱의 마지막 값만 적용한다
        };

        /** @brief 노드 하나에서 바인딩이 읽는 매개변수 칸과 출력 포트 번호입니다. 칸 순서는 `BindingInfo::_arrParamName` 과 같다. */
        struct BoundParams
        {
            GimmickParamSlot _arrSlot[kMaxBoundParam]{};
            int32            _outputPort{ constant::invalid_index::kInt32 }; ///< `BindingInfo::_pOutput` 의 포트 번호(`Gimmick::resolveOutput`). 읽는 출력이 없으면 무효 값(음수)
        };

        /** @brief 이번 틱에 읽은 충격 트리거 몫 하나입니다(틱 뒤에 그만큼 비운다). */
        struct TriggerRead
        {
            TComponentHandle<GimmickTriggerComponent> _trigger{};
            GimmickTriggerImpulse                     _read{};
            Binding                                   _binding{ Binding::None };
        };

        void resolveNodeBindings();
        /** @brief 트리거 노드에 대상 트리거 값을 넣습니다 — 읽기만 한다. 충격(피해 · 사용)은 @p bFirstStep 에서만 읽고 `_listTriggerRead` 에 적는다. */
        void pullTriggers( const GameObjectManager& manager, bool bFirstStep );
        /**
         * @brief 압력판 노드의 겹친 무게를 사본(`_listPlateWeight`)으로 받습니다. 틱 밖 · 틱 뒤(게임 스레드)에서 부른다.
         * @details 무게는 겹친 오브젝트(같은 그룹에서 틱할 수 있는 남)의 컴포넌트를 읽는다 — 틱의 스텝은 지난 틱 뒤의 사본을 쓴다.
         */
        void    refreshPlateWeights( const GameObjectManager& manager );
        float32 readTriggerImpulse( const GimmickTriggerComponent& trigger, Binding binding, bool bFirstStep );
        /**
         * @brief Spawner 노드 @p node 가 세워 지금 살아 있는 오브젝트 수입니다(`GimmickSpawnedComponent`). 노드의 maxAlive 가 이 수를 본다.
         * @details 이번 틱의 앞 스텝이 켠 스폰(`_listPendingPulse`)도 센다 — 틱 뒤에야 서므로 빼면 한 틱의 여러 스텝이 상한을 넘겨 낸다.
         */
        int32 countLiveSpawns( const GameObjectManager& manager, int32 node ) const;
        /** @brief 지금 스텝에 켜진 펄스 작동기를 `_listPendingPulse` 에 붙입니다. */
        void recordPulse();
        /** @brief 지금 상태로 작동기를 바로 적용합니다(틱 밖 — 시작 · 복원 · `stepOnce`). */
        void applyActuators( GameObjectManager& manager );
        /** @brief 모아 둔 일을 적용합니다: 읽은 충격 몫 비우기, 펄스를 (스텝, 노드) 순서로, 상태 작동기를 마지막 값으로(틱 뒤 · 틱 밖). */
        void applyPendingActuators( GameObjectManager& manager );
        void applyActuator( GameObjectManager& manager, int32 node, Binding binding );
        /**
         * @brief `Flag` 노드의 플래그를 씬의 열린 월드 플래그(`IGameFlagsOwner::findOpen`)에 맞춥니다. 틱 밖 · 틱 뒤(게임 스레드)에서 부른다.
         * @details 플래그 주인이 없으면 쓰지 않는다. @p bReportMissingOwner 이면 그때 오류를 한 번(다시 지을 때까지) 남긴다 — 시작 · 복원은 판 상태가 아직 열리기 전일 수 있어 틱에서만 알린다.
         */
        void applyFlags( const GameObjectManager& manager, bool bReportMissingOwner );
        void storeState();
        /**
         * @brief 저장 상태(씬, 프리팹, 레벨 세이브의 `_state`, 체크포인트)를 회로에 적용하는 유일한 경로입니다. `onPostLoad`, `onBeginPlay`, `restoreCheckpoint` 가 이것을 거칩니다.
         * @details 노드가 늘거나 줄었으면 경고 한 줄 뒤 이어 간다. 같은 id 인데 종류 · 상태 버전이 바뀐 노드가 있으면 오류를 `_issues` 와 로그에 남기고
         *          회로를 비워 돌지 않게 한다. 처음 상태로 조용히 바꾸면 레벨 세이브의 진행이 경고 한 줄로만 사라진다.
         */
        void applySavedState( const GimmickState& state );
        /** @brief 상태를 바꾼 뒤 액추에이터 자세를 다시 적용하고 `_state` 를 맞춥니다. */
        void              commitRestoredState();
        const GameObject* resolveTarget( const GameObjectManager& manager, int32 node ) const;
        GameObject*       resolveTarget( GameObjectManager& manager, int32 node ) const;
        float32           computeProximity( const GameObjectManager& manager, int32 node, const GameObject& target );
        float32           computeLaserBlocked( const GameObjectManager& manager, int32 node, const GameObject& target ) const;
        /** @brief 종류 이름의 바인딩 줄입니다. 게임이 추가한 종류는 nullptr(바인딩 None)입니다. */
        static const BindingInfo* findBinding( const hashed_string& type );
        /**
         * @brief 노드마다 바인딩이 읽는 매개변수를 칸으로, 출력을 포트 번호로 바꿔 `_listBoundParam` 에 둡니다. 종류가 선언하지 않은 이름이 있으면 `_issues` 에 오류를 적고 false 입니다.
         * @details `rebuild` 가 회로를 만든 직후 부른다(핫 리로드 · 속성 변경도 `rebuild` 를 거친다). 이름은 여기서 한 번만 대조하고, 그 뒤에는 칸 · 번호로만 읽으므로 오타가 기본값으로 바뀌지 않는다.
         */
        [[nodiscard]] bool      linkParams();
        const GimmickParamSlot& getBoundParam( int32 node, uint32 index ) const { return _listBoundParam[static_cast<size_t>( node )]._arrSlot[index]; }
        int32                   getBoundOutput( int32 node ) const { return _listBoundParam[static_cast<size_t>( node )]._outputPort; }

    private:
        PROPERTY( Category = "Circuit", DisplayName = "Nodes" )
        vector<GimmickNodeDesc> _listNode{};
        PROPERTY( Category = "Circuit", DisplayName = "Node Targets", Tooltip = "Object each node reads or drives, by node index; empty is this object" )
        vector<GameObjectHandle> _listNodeTarget{};
        PROPERTY( Category = "Circuit", DisplayName = "Wires" )
        vector<GimmickWireDesc> _listWire{};
        /** @brief 기믹 그래프 창의 주석 상자입니다(회로는 읽지 않는다 — `GraphCommentBox`). */
        PROPERTY( Category = "Circuit", HideInInspector, Tooltip = "Comment boxes of the gimmick graph editor; the circuit does not read them" )
        vector<GraphCommentBox> _listComment{};
        PROPERTY( RuntimeState, Category = "Circuit", DisplayName = "Rest Poses", Tooltip = "Actuator rest poses captured at first play (runtime)" )
        vector<GimmickRestPose> _listRestPose{};
        PROPERTY( RuntimeState, HideInInspector )
        GimmickState _state{};
        /** @brief 잡은 체크포인트입니다. 비어 있으면 잡은 것이 없다. 키 · 세이브 뒤의 `restoreCheckpoint` 가 기록과 같은 자리로 돌아가도록 상태에 싣는다. */
        PROPERTY( RuntimeState, HideInInspector )
        GimmickState _checkpoint{};
        PROPERTY( Category = "Circuit", DisplayName = "Step Time", Min = 0.001, Tooltip = "Fixed simulation step", Units = s )
        float32 _stepTime{ constant::time::kDefaultFixedStepSeconds };

        PROPERTY( Transient )
        Gimmick _circuit;
        PROPERTY( CustomState )
        DeferredStateRestore _restore; ///< 시작 전에 받은 상태
        PROPERTY( Transient )
        vector<Binding> _listBinding;
        PROPERTY( Transient )
        vector<BoundParams> _listBoundParam; ///< 노드마다 바인딩이 읽는 매개변수 칸(`linkParams`)
        PROPERTY( Transient )
        vector<TagContainer> _listNodeTag; ///< 노드마다 근접 트리거의 태그(`resolveNodeBindings` 가 `tag` 매개변수에서 한 번 만든다). 근접 노드가 아니거나 태그가 없으면 비어 있다
        PROPERTY( Transient )
        vector<GameObject*> _listTagged; ///< 근접 노드가 태그 색인의 답을 받는 버퍼(용량 재사용, `TagIndex::findObjectsWithTags`)
        PROPERTY( Transient )
        vector<int32> _listPulsePort; ///< 노드마다 펄스 작동기의 출력 포트 번호(피해 틱 · 스폰 · 재생). 상태 작동기 · 트리거는 무효 값(음수)
        PROPERTY( Transient )
        vector<int32> _listPendingPulse; ///< 이번 틱 스텝들이 켠 펄스 노드((스텝, 노드) 순서). 틱 뒤 `applyPendingActuators` 가 돌리고 비운다
        PROPERTY( Transient )
        vector<TriggerRead> _listTriggerRead; ///< 이번 틱에 읽은 충격 트리거 몫. 틱 뒤에 그만큼 비운다
        PROPERTY( Transient )
        vector<float32> _listPlateWeight; ///< 노드마다 압력판의 겹친 무게 사본(`refreshPlateWeights`, 틱 밖 · 틱 뒤에 받는다). 압력판이 아니면 0
        PROPERTY( Transient )
        vector<GimmickFlagBinding> _listFlagBinding; ///< `Flag` 노드와 그 월드 플래그(`rebuild` 가 모은다. 다 묶지 못하면 회로를 짓지 않는다)
        PROPERTY( Transient )
        ValidationContext _issues;
        PROPERTY( Transient )
        IdentityToken _contentRevision; ///< `getContentRevision`
        PROPERTY( Transient )
        uint8 _bFlagOwnerMissingReported : 1; ///< 플래그 주인이 없다는 오류를 이미 남겼다(`rebuild` 가 내린다)
    };
} // namespace sw
