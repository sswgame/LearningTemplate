/**
 * @file LogicCircuitComponent.h
 * @brief 씬과 프리팹에 저장되는 논리 회로입니다. 노드와 배선 목록(PROPERTY)으로 `LogicCircuit` 을 만들고, 센서 값을 오브젝트에서 읽고, 액추에이터를 오브젝트에 적용합니다.
 * @details 노드마다 대상 오브젝트(`_listNodeTarget`, 비어 있으면 이 컴포넌트의 소유자)를 핸들로 가리킨다. 저장된 참조는 이름이 아니라 id 이므로 씬과 프리팹을 로드할 때
 *          그 id 를 이번 실행의 오브젝트로 옮긴다. 로드(`onPostLoad`)에서 정의를 검증하고, 알 수 없는 종류, 노드, 포트, 매개변수는 오류로 남긴다. 오류가 있으면 회로는 돌지 않는다.
 *
 *          센서 노드가 읽는 값은 다음과 같다. Volume 은 대상의 `LogicCircuitSensorComponent` 에 겹친 수, PressurePlate 는 겹친 무게, Damage 와 Interaction 은 쌓인 피해와 사용 횟수이다.
 *          Signal 은 신호이고, Laser 는 대상 위치에서 `direction`(대상 회전 적용) × `range` 광선이 막혔는지 여부(`WorldQuery`)이며, Proximity 는 `tag` 를 가진 가장 가까운
 *          오브젝트까지의 거리이다(`planar` 이면 Z 를 뺀 2D 거리). 액추에이터는 다음과 같이 동작한다. Door, Elevator, Rotator 는 플레이 시작 시점의 로컬 자세(`_listRestPose`)에 값을 더한다.
 *          Mover 는 대상(없으면 소유자)의 `SplineComponent` 월드 곡선 위의 위치를 월드 위치로 쓴다. Light 는 `LightComponent` 의 세기를, Enable 은 오브젝트의 켜기와 끄기를 바꾼다.
 *          Spawner 는 프리팹을 스폰하고, Sound 는 `GameSound` 를 재생하며, Hazard 는 켜져 있는 동안 대상 센서에 겹친 것들에게 피해를 준다(맞음 길과 그쪽 센서의 Damage).
 *          모두 2D(XY 평면)와 3D 에서 같게 동작한다. 위치, 회전, 축은 데이터의 벡터를 그대로 쓴다.
 *
 *          고정 스텝으로 돈다(`_stepTime`). 스텝을 실행한 틱마다 회로 상태를 `_state`(PROPERTY, `LogicCircuitState`)에 써 두므로, 레벨 세이브와 핫 리로드와 플레이 복원이
 *          그 상태에서 이어진다(자기 기술형 A). 체크포인트는 `captureCheckpoint` 와 `restoreCheckpoint` 로, 처음 상태로의 복귀는 `resetCircuit` 으로 한다.
 *          체크포인트는 프로세스 밖으로 나가지 않으므로 바이트가 아니라 값으로 둔다. 롤백 · 넷 스냅샷은 `LogicCircuitStateBundle` 이 스키마 결합형으로 싣는다.
 *
 *          저장 상태를 회로에 적용하는 경로는 `applySavedState` 하나다(로드, 플레이 시작, 체크포인트). 상태는 노드 id 로 짝짓고(`LogicCircuit::loadState`),
 *          노드가 늘거나 준 것은 경고 뒤 이어 가며, 같은 id 인데 종류나 상태 버전이 바뀐 노드가 있으면 오류를 남기고 회로를 돌리지 않는다. 조용히 처음 상태로 바꾸지 않는다.
 *          씬 · 프리팹 저작 저장에도 이 런타임 상태가 들어갈 수 있다(지금 저장 문맥이 레벨 세이브와 같다). 저작 저장에서 빼는 표시는 옛 `C-53` 다(LogicCircuitState).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/GraphCommentBox.h"
#include "Engine/Foundation/ComponentHandle.h"
#include "Engine/Foundation/GameObjectHandle.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Reflection/ReflectionValidation.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Gameplay/Mechanism/Circuit/LogicCircuit.h"
#include "GameFramework/Runtime/Gameplay/Mechanism/Circuit/LogicCircuitNodeDesc.h"
#include "GameFramework/Runtime/Gameplay/Mechanism/Trigger/LogicCircuitSensorComponent.h"

namespace sw
{
    class GameObjectManager;
} // namespace sw

namespace sw
{
    /** @brief 액추에이터 대상의 쉬는 자세입니다. 플레이를 처음 시작할 때 한 번 기록해 저장합니다. 그래서 핫 리로드나 세이브 로드를 해도 움직이던 위치를 쉬는 자세로 착각하지 않습니다. */
    REFLECT()
    struct SW_GF_API LogicCircuitRestPose
    {
        REFLECT_BODY();

        PROPERTY( Units = m )
        float3 _position{}; ///< `getZeroOriginPosition` — 루트면 절대 자리다(월드 원점을 옮겨도 쉬는 자리가 그대로)
        PROPERTY( Units = rad )
        float3 _rotation{};
        PROPERTY()
        float32 _intensity{ 1.0f };
        PROPERTY()
        bool _bCaptured{ false };
    };
} // namespace sw

namespace sw
{
    /**
     * @class LogicCircuitComponent
     * @brief 논리 회로 하나를 씬에 둡니다. 레벨 하나에 여러 개를 둘 수 있고(퍼즐마다), 프리팹 안에 넣으면 그 프리팹의 장치가 됩니다(점프대, 문).
     */
    REFLECT( Category = "Mechanism", DisplayName = "Logic Circuit Circuit", Tooltip = "Sensors, operators and actuators wired in data; fixed-step and deterministic" )
    class SW_GF_API LogicCircuitComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LogicCircuitComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        LogicCircuitComponent();
        virtual ~LogicCircuitComponent() override = default;

        void onPostLoad() override;
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        void onPropertyChanged( hashed_string propertyName ) override;

        /** @brief 노드를 추가합니다. 코드로 만드는 회로와 테스트에 씁니다. @p target 이 비어 있으면 소유자입니다. 다음 `rebuild` 부터 반영됩니다. */
        void addNode( const hashed_string& id, const hashed_string& kind, string_view params, GameObjectHandle target = GameObjectHandle{} );
        /** @brief 배선을 추가합니다("node.Output", "node.Input"). */
        void addWire( string_view from, string_view to, bool bInvert = false );
        void clearCircuit();

        /** @brief 저장된 목록으로 정의를 만듭니다. 매개변수 문자열이 깨졌으면 그 이유를 @p context 에 적습니다. */
        void makeDef( LogicCircuitDef& outDef, ValidationContext& context ) const;
        /** @brief 정의를 다시 검증하고 회로를 만든 뒤 오류를 로그로 냅니다. 회로를 만들었으면 true 입니다. 회로 상태는 처음으로 돌아갑니다. */
        bool rebuild();
        /** @brief 센서를 읽고, 한 스텝 진행하고, 액추에이터를 적용합니다. 테스트와 일시정지 중 한 스텝 진행에 씁니다. */
        void stepOnce();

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
         * @return 회로가 없거나 상태가 이 회로와 정확히 맞지 않으면(`LogicCircuitStateMatch::Exact` 가 아니면) 아무것도 바꾸지 않고 false 입니다. 그 의미는 부르는 쪽이 정합니다.
         */
        [[nodiscard]] bool restoreState( const LogicCircuitState& state );

        const LogicCircuit& getCircuit() const { return _circuit; }
        LogicCircuit&       getCircuit() { return _circuit; }
        /** @brief 지난 `rebuild` · 노드 연결 · 저장 상태 적용의 문제입니다. 노드의 문제는 출처 id 가 그 노드 id 의 해시입니다(`LogicCircuit::populate`). */
        const vector<ValidationIssue>& getIssues() const { return _issues.getIssues(); }
        const LogicCircuitState&       getState() const { return _state; }
        optional<int32>                findNode( const hashed_string& id ) const { return _circuit.findNode( id ); }

    private:
        /** @brief 노드가 센서로서 무엇을 읽고, 액추에이터로서 무엇을 적용하는지 나타냅니다. 종류 이름으로 정하며, 게임이 추가한 종류는 None 입니다. */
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
            Enable
        };

        /** @brief 이번 틱에 읽은 충격 센서 몫 하나입니다(틱 뒤에 그만큼 비운다). */
        struct SensorRead
        {
            TComponentHandle<LogicCircuitSensorComponent> _sensor{};
            LogicCircuitSensorImpulse                     _read{};
            Binding                                       _binding{ Binding::None };
        };

        void bindNodes();
        /** @brief 센서 노드에 대상 센서 값을 넣습니다 — 읽기만 한다. 충격(피해 · 사용)은 @p bFirstStep 에서만 읽고 `_listSensorRead` 에 적는다. */
        void pullSensors( const GameObjectManager& manager, bool bFirstStep );
        /**
         * @brief 압력판 노드의 겹친 무게를 사본(`_listPlateWeight`)으로 받습니다. 틱 밖 · 틱 뒤(게임 스레드)에서 부른다.
         * @details 무게는 겹친 오브젝트(같은 그룹에서 틱할 수 있는 남)의 컴포넌트를 읽는다 — 틱의 스텝은 지난 틱 뒤의 사본을 쓴다.
         */
        void    refreshPlateWeights( const GameObjectManager& manager );
        float32 readSensorImpulse( const LogicCircuitSensorComponent& sensor, Binding binding, bool bFirstStep );
        /** @brief 지금 스텝에 켜진 펄스 작동기를 `_listPendingPulse` 에 붙입니다. */
        void recordPulse();
        /** @brief 지금 상태로 작동기를 바로 적용합니다(틱 밖 — 시작 · 복원 · `stepOnce`). */
        void applyActuators( GameObjectManager& manager );
        /** @brief 모아 둔 일을 적용합니다: 읽은 충격 몫 비우기, 펄스를 (스텝, 노드) 순서로, 상태 작동기를 마지막 값으로(틱 뒤 · 틱 밖). */
        void applyPendingActuators( GameObjectManager& manager );
        void applyActuator( GameObjectManager& manager, int32 node, Binding binding );
        void storeState();
        /**
         * @brief 저장 상태(씬, 프리팹, 레벨 세이브의 `_state`, 체크포인트)를 회로에 적용하는 유일한 경로입니다. `onPostLoad`, `onBeginPlay`, `restoreCheckpoint` 가 이것을 거칩니다.
         * @details 노드가 늘거나 줄었으면 경고 한 줄 뒤 이어 간다. 같은 id 인데 종류 · 상태 버전이 바뀐 노드가 있으면 오류를 `_issues` 와 로그에 남기고
         *          회로를 비워 돌지 않게 한다. 처음 상태로 조용히 바꾸면 레벨 세이브의 진행이 경고 한 줄로만 사라진다.
         */
        void applySavedState( const LogicCircuitState& state );
        /** @brief 상태를 바꾼 뒤 액추에이터 자세를 다시 적용하고 `_state` 를 맞춥니다. */
        void              commitRestoredState();
        const GameObject* resolveTarget( const GameObjectManager& manager, int32 node ) const;
        GameObject*       resolveTarget( GameObjectManager& manager, int32 node ) const;
        float32           computeProximity( const GameObjectManager& manager, int32 node, const GameObject& target );
        float32           computeLaserBlocked( const GameObjectManager& manager, int32 node, const GameObject& target ) const;
        static Binding    findBinding( const hashed_string& kind );

    private:
        PROPERTY( Category = "Circuit", DisplayName = "Nodes" )
        vector<LogicCircuitNodeDesc> _listNode;
        PROPERTY( Category = "Circuit", DisplayName = "Node Targets", Tooltip = "Object each node reads or drives, by node index; empty is this object" )
        vector<GameObjectHandle> _listNodeTarget;
        PROPERTY( Category = "Circuit", DisplayName = "Wires" )
        vector<LogicCircuitWireDesc> _listWire;
        /** @brief 논리 회로 그래프 창의 주석 상자입니다(회로는 읽지 않는다 — `GraphCommentBox`). */
        PROPERTY( Category = "Circuit", HideInInspector, Tooltip = "Comment boxes of the logic circuit graph editor; the circuit does not read them" )
        vector<GraphCommentBox> _listComment;
        PROPERTY( RuntimeState, Category = "Circuit", DisplayName = "Rest Poses", Tooltip = "Actuator rest poses captured at first play (runtime)" )
        vector<LogicCircuitRestPose> _listRestPose;
        PROPERTY( RuntimeState, HideInInspector )
        LogicCircuitState _state;
        PROPERTY( Category = "Circuit", DisplayName = "Step Time", Min = 0.001, Tooltip = "Fixed simulation step", Units = s )
        float32 _stepTime;

        SW_TRANSIENT LogicCircuit _circuit;
        SW_TRANSIENT vector<Binding> _listBinding;
        SW_TRANSIENT vector<TagContainer> _listNodeTag;    ///< 노드마다 근접 센서의 태그(`bindNodes` 가 `tag` 매개변수에서 한 번 만든다). 근접 노드가 아니거나 태그가 없으면 비어 있다
        SW_TRANSIENT vector<GameObject*> _listTagged;      ///< 근접 노드가 태그 색인의 답을 받는 버퍼(용량 재사용, `TagIndex::findObjectsWithTags`)
        SW_TRANSIENT vector<hashed_string> _listPulsePort; ///< 노드마다 펄스 작동기의 출력 이름(피해 틱 · 스폰 · 재생). 상태 작동기 · 센서는 비어 있다
        SW_TRANSIENT vector<int32> _listPendingPulse;      ///< 이번 틱 스텝들이 켠 펄스 노드((스텝, 노드) 순서). 틱 뒤 `applyPendingActuators` 가 돌리고 비운다
        SW_TRANSIENT vector<SensorRead> _listSensorRead;   ///< 이번 틱에 읽은 충격 센서 몫. 틱 뒤에 그만큼 비운다
        SW_TRANSIENT vector<float32>   _listPlateWeight;   ///< 노드마다 압력판의 겹친 무게 사본(`refreshPlateWeights`, 틱 밖 · 틱 뒤에 받는다). 압력판이 아니면 0
        SW_TRANSIENT ValidationContext _issues;
        SW_TRANSIENT LogicCircuitState _checkpoint; ///< 비어 있으면 잡은 체크포인트가 없다
    };
} // namespace sw
