#include "pch.h"

#include "Engine/World/Object/Component/Component.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/String/Name/TagID.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/Component/StateHashContext.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/SpawnedChildRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "sw/config/ScriptReadMembers/Component.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectValueOps.h"
#include "Foundation/Reflection/ReflectedValue.h"

namespace sw
{
    namespace
    {
        struct ComponentInternal
        {
            using FoldNumberFunction = void ( * )( Hasher& inoutBuilder, const void* pValue );

            /** @brief num 값 하나를 접습니다. 실수의 -0 · NaN 은 `Hasher::addValue` 가 맞추고, 정수는 바이트 그대로다. */
            template <typename T>
            static void hashCombineNumber( Hasher& inoutBuilder, const void* pValue )
            {
                inoutBuilder.add( *static_cast<const T*>( pValue ) );
            }

            /** @brief State 역할인 num 줄이면 그 타입의 접기, 아니면 nullptr 입니다. */
            template <typename T, bool bNumber>
            static constexpr FoldNumberFunction pickFoldNumber()
            {
                if constexpr ( bNumber )
                    return &hashCombineNumber<T>;
                else
                    return nullptr;
            }

            static FoldNumberFunction findFoldNumber( const ReflectBuiltinIndex builtinIndex )
            {
                static constexpr FoldNumberFunction kArrFoldNumber[] = {
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, ... ) pickFoldNumber<CppType, ReflectBuiltinTraitTable::get( ReflectBuiltinIndex::k##CanonicalName ).isStateNumber()>(),
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
                };
                return builtinIndex < ReflectBuiltinIndex::kCount ? kArrFoldNumber[static_cast<size_t>( builtinIndex )] : nullptr;
            }

            /** @brief f32 · i32 · angle 성분을 접습니다. float32 는 -0 · NaN 을 맞추고, int32 는 바이트 그대로다. */
            static void hashCombineComponents( Hasher& inoutBuilder, const ReflectBuiltinStateForm stateForm, const uint8 count, const void* pValue )
            {
                for ( uint8 index = 0; index < count; ++index )
                {
                    if ( stateForm == ReflectBuiltinStateForm::Int32s )
                        inoutBuilder.add( static_cast<const int32*>( pValue )[index] );
                    else
                        inoutBuilder.add( static_cast<const float32*>( pValue )[index] );
                }
            }

            /**
             * @brief 오브젝트 핸들 하나를 가리키는 오브젝트의 이름으로 접습니다. 비었으면 0, 매니저에서 찾지 못하면(지워진 대상) 2 를 접습니다.
             * @details objectID 는 엔진 범위 발급기가 단조로 낸다. 키 복원은 같은 프로세스에서 오브젝트 id 를 지키지만 그 뒤에 세운 오브젝트(버린 픽업)는 기록 때와 다른 id 를 받아,
             *          그것을 가리키는 칸(상호작용 대상)이 재생에서만 갈렸다. 씬 상태 해시가 오브젝트를 이름으로 짝짓는 것(`GameObjectHash::collectObjects`)과 같은 정체를 쓴다.
             */
            static void hashCombineObjectHandle( Hasher& inoutBuilder, const GameObjectHandle& handle, const GameObjectManager* pManager )
            {
                if ( handle.objectID() == 0 )
                {
                    inoutBuilder.add( uint8{ 0 } );
                    return;
                }
                const GameObject* const pTarget = pManager != nullptr ? pManager->resolveGameObject( handle ) : nullptr;
                if ( pTarget == nullptr )
                {
                    inoutBuilder.add( uint8{ 2 } );
                    return;
                }
                inoutBuilder.add( uint8{ 1 } );
                inoutBuilder.add( pTarget->getName() );
            }

            /**
             * @brief 잎 값 하나를 접습니다. 형식이 State 역할 밖이면 false 입니다(부르는 쪽이 멈춘다).
             * @details 내장 타입은 `ReflectBuiltins.xxx` 의 State 역할 · Layout 이 정한다(`StateIO::reflected` 와 같은 칸). Layout 이 none 인 State 타입만 손으로 접는다.
             *          값 하나로 싣는 형식(`REFLECT( Value )`)은 자기 `hashState` 로 접는다.
             */
            static bool hashCombineLeaf( Hasher& inoutBuilder, const ReflectValueTypeInfo& facts, const void* pValue, const GameObjectManager* pManager )
            {
                const ReflectBuiltinIndex builtinIndex = facts._builtinIndex;
                if ( builtinIndex != ReflectBuiltinIndex::kNone )
                {
                    const ReflectBuiltinTraits traits = ReflectBuiltinTraitTable::get( builtinIndex );
                    if ( traits.hasRole( ReflectBuiltinRole::State ) == false )
                        return false;
                    const ReflectBuiltinStateForm stateForm = traits.getStateForm(); // 모양마다의 길은 목록(`SW_REFLECT_BUILTIN_LAYOUT_LIST`)이 정한다
                    switch ( stateForm )
                    {
                        case ReflectBuiltinStateForm::Number:
                        {
                            findFoldNumber( builtinIndex )( inoutBuilder, pValue );
                            return true;
                        }
                        case ReflectBuiltinStateForm::Float32s:
                        case ReflectBuiltinStateForm::Int32s:
                        {
                            hashCombineComponents( inoutBuilder, stateForm, ReflectBuiltinInfo::getBuiltinComponentCount( builtinIndex ), pValue );
                            return true;
                        }
                        case ReflectBuiltinStateForm::NotCarried: // State 가 될 수 없는 모양이다(`ReflectBuiltinTraitTable::isStateCarried`)
                        {
                            return false;
                        }
                        case ReflectBuiltinStateForm::Hand:
                        {
                            break;
                        }
                    }
                    switch ( builtinIndex ) // 손 처리기 — 목록은 `ReflectBuiltinTraitTable::hasStateHandHandler` 하나다
                    {
                        case ReflectBuiltinIndex::kbool:
                        {
                            inoutBuilder.add( static_cast<uint8>( *static_cast<const bool*>( pValue ) ? 1 : 0 ) );
                            return true;
                        }
                        case ReflectBuiltinIndex::kstring:
                        {
                            inoutBuilder.add( *static_cast<const string*>( pValue ), TextCase::Exact );
                            return true;
                        }
                        case ReflectBuiltinIndex::khashed_string:
                        {
                            inoutBuilder.add( *static_cast<const hashed_string*>( pValue ) );
                            return true;
                        }
                        case ReflectBuiltinIndex::kGameObjectHandle:
                        {
                            hashCombineObjectHandle( inoutBuilder, *static_cast<const GameObjectHandle*>( pValue ), pManager );
                            return true;
                        }
                        case ReflectBuiltinIndex::kDuration:
                        {
                            inoutBuilder.add( static_cast<const Duration*>( pValue )->toNanoseconds() );
                            return true;
                        }
                        case ReflectBuiltinIndex::kTagID:
                        {
                            inoutBuilder.add( static_cast<const TagID*>( pValue )->getID() ); // 이름 해시 — 실행이 달라도 같은 이름이면 같다
                            return true;
                        }
                        default:
                        {
                            return false;
                        }
                    }
                }
                if ( facts._pEnum != nullptr )
                {
                    inoutBuilder.add( facts._pEnum->readValueFromMemory( pValue ) );
                    return true;
                }
                const ReflectValueOps* const pValueOps = facts.findValueOps();
                if ( pValueOps == nullptr || pValueOps->_pHashState == nullptr ) // 해시 함수가 없는 값 형식은 조용히 빠지지 않고 부르는 쪽이 멈춘다
                    return false;
                pValueOps->_pHashState( inoutBuilder, pValue, StateHashContext{ pManager } );
                return true;
            }

            /** @brief 값 형식이 낸 상태 코덱(`PropertyInfo::_pStateValue`)이 쓰는 바이트를 접습니다 — 상태 바이트가 같으면 해시도 같다. 코덱이 없으면 false 입니다. */
            static bool hashCombineStateValue( Hasher& inoutBuilder, const PropertyInfo& prop, const void* pValue )
            {
                if ( prop._pStateValue == nullptr )
                    return false;
                vector<uint8> bytes;
                StateIO::writeStateValue( prop._pStateValue, pValue, bytes );
                inoutBuilder.add( bytes.data(), bytes.size() );
                return true;
            }

            [[noreturn]] static void stopForUnsupportedField( const TypeInfo& owner, const PropertyInfo& prop )
            {
                FatalFormat::reportFatalError( "state field '%#::%#' (%#) cannot be folded into the state hash - use a builtin with the State role (ReflectBuiltins.xxx), an enum, a reflected struct, a REFLECT( Value ) type with hashState, a value type "
                                               "with its own state codec (StateIO::findStateValue) or a sequence of those, "
                                               "or keep the value out of RuntimeState and fold it in a hashCombineState override",
                                               owner._fullyQualifiedName.c_str(), prop._name.c_str(), prop._typeName.c_str() );
            }

            /** @brief 상태 칸 하나를 접습니다. 구조체 값 · 구조체 원소는 걷기가 안쪽 칸으로 내려가 접으므로 여기서는 원소 수만 접는다. */
            static ReflectVisitFlow hashCombineField( Hasher& inoutBuilder, const ReflectPropertyVisitor& propertyVisitor, const ReflectVisitConstField& field, const GameObjectManager* pManager )
            {
                const PropertyInfo& prop = field._property;
                if ( prop._bIsBitField == SW_TRUE )
                {
                    inoutBuilder.add( static_cast<uint8>( prop.getValue<bool>( field._pObject ) ? 1 : 0 ) );
                    return ReflectVisitFlow::Continue;
                }
                if ( prop._bIsContainer == SW_TRUE )
                {
                    const ISequenceContainerWrapper* pSequence = prop.findStateSequence(); // 상태 직렬화와 같은 판정 — 집합처럼 차례가 없는 컨테이너는 해시가 실행마다 달라진다
                    if ( pSequence == nullptr )
                        stopForUnsupportedField( field._owner, prop );
                    const size_t elementCount = pSequence->getSize( field._pValue );
                    inoutBuilder.add( static_cast<uint32>( elementCount ) );
                    const ReflectValueTypeInfo elementFacts = prop.resolveElementTypes( propertyVisitor.getRegistry() ); // 칸마다 한 번 — 원소마다 이름으로 찾지 않는다
                    if ( elementFacts.findStructType() != nullptr )
                        return ReflectVisitFlow::Continue;
                    for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                    {
                        const void* pElement = pSequence->getElementConst( field._pValue, elementIndex );
                        if ( hashCombineLeaf( inoutBuilder, elementFacts, pElement, pManager ) == false && hashCombineStateValue( inoutBuilder, prop, pElement ) == false )
                            stopForUnsupportedField( field._owner, prop );
                    }
                    return ReflectVisitFlow::Continue;
                }
                const ReflectValueTypeInfo valueFacts = prop.resolveValueTypes( propertyVisitor.getRegistry() );
                if ( valueFacts.findStructType() != nullptr )
                    return ReflectVisitFlow::Continue;
                if ( hashCombineLeaf( inoutBuilder, valueFacts, field._pValue, pManager ) == false && hashCombineStateValue( inoutBuilder, prop, field._pValue ) == false )
                    stopForUnsupportedField( field._owner, prop );
                return ReflectVisitFlow::Continue;
            }
        };
    } // namespace

    Component::SubTickTable::SubTickTable()
        : _activeMask{ 0 }
        , _listRecord{}
    {
    }

    const vector<SubTickPrerequisite>* Component::SubTickTable::findPrerequisites( uint32 subTickID ) const
    {
        const SubTickRecord* pInfo = VectorUtil::findBy<&SubTickRecord::_subTickID>( _listRecord, subTickID );
        return pInfo != nullptr ? &pInfo->_listPrerequisite : nullptr;
    }

    bool Component::SubTickTable::isActiveSlow( uint32 subTickID ) const
    {
        const SubTickRecord* pInfo = VectorUtil::findBy<&SubTickRecord::_subTickID>( _listRecord, subTickID );
        return pInfo != nullptr && pInfo->isRunnable();
    }

    bool Component::SubTickTable::isGameThread( uint32 subTickID ) const
    {
        const SubTickRecord* pInfo = VectorUtil::findBy<&SubTickRecord::_subTickID>( _listRecord, subTickID );
        return pInfo != nullptr && pInfo->_thread == SubTickThread::GameThread;
    }

    void Component::SubTickTable::add( uint32 subTickID, TickGroup group, TickPhase phase, uint8 priority, Duration interval, SubTickThread thread )
    {
        SubTickRecord* pInfo = VectorUtil::findBy<&SubTickRecord::_subTickID>( _listRecord, subTickID );
        if ( pInfo == nullptr )
        {
            pInfo             = &_listRecord.emplace_back();
            pInfo->_subTickID = subTickID;
        }
        pInfo->_interval = interval;
        pInfo->_group    = group;
        pInfo->_phase    = phase;
        pInfo->_priority = priority;
        pInfo->_thread   = thread;
        pInfo->_bActive  = SW_TRUE;
        setRunnable( subTickID, true );
    }

    bool Component::SubTickTable::remove( uint32 subTickID )
    {
        const optional<size_t> index = VectorUtil::findIndexBy<&SubTickRecord::_subTickID>( _listRecord, subTickID );
        if ( index.has_value() == false )
            return false;
        VectorUtil::removeAt( _listRecord, static_cast<size_t>( *index ) );
        return true;
    }

    void Component::SubTickTable::setRunnable( uint32 subTickID, bool bRunnable )
    {
        if ( subTickID < kMaskCount )
        {
            if ( bRunnable )
                _activeMask.fetch_or( 1ULL << subTickID, std::memory_order_release );
            else
                _activeMask.fetch_and( ~( 1ULL << subTickID ), std::memory_order_release );
            return;
        }
        // 틱 중에는 목록의 모양이 얼어 있다(구조 변경은 미룬다) — 다른 워커가 원소의 원자 칸만 쓴다.
        if ( SubTickRecord* pInfo = VectorUtil::findBy<&SubTickRecord::_subTickID>( _listRecord, subTickID ) )
            pInfo->setRunnable( bRunnable );
    }

    bool Component::SubTickTable::addPrerequisite( uint32 subTickID, const SubTickHandle& prerequisiteHandle, TickPrerequisiteType type, bool& outbChanged )
    {
        outbChanged          = false;
        SubTickRecord* pInfo = VectorUtil::findBy<&SubTickRecord::_subTickID>( _listRecord, subTickID );
        if ( pInfo == nullptr )
        {
            if ( subTickID != 0 )
                return false;
            // 주 틱 칸은 맨 앞에 둔다. `forEach` · `hasSubTicks` 가 앞 한 칸만 보고 건너뛴다.
            _listRecord.insert( _listRecord.begin(), SubTickRecord{} );
            pInfo = &_listRecord.front();
        }
        for ( SubTickPrerequisite& prerequisite : pInfo->_listPrerequisite )
        {
            if ( prerequisite._handle != prerequisiteHandle )
                continue;
            outbChanged        = prerequisite._type != type;
            prerequisite._type = type; // 같은 간선의 종류만 바뀌었다 — 스테이지가 레벨 · 태스크 간선을 다시 가른다
            return true;
        }
        pInfo->_listPrerequisite.push_back( SubTickPrerequisite{ prerequisiteHandle, type } );
        outbChanged = true;
        return true;
    }

    bool Component::SubTickTable::removePrerequisite( uint32 subTickID, const SubTickHandle& prerequisiteHandle )
    {
        SubTickRecord* pInfo = VectorUtil::findBy<&SubTickRecord::_subTickID>( _listRecord, subTickID );
        if ( pInfo == nullptr )
            return false;
        for ( size_t index = 0; index < pInfo->_listPrerequisite.size(); ++index )
        {
            if ( pInfo->_listPrerequisite[index]._handle != prerequisiteHandle )
                continue;
            VectorUtil::removeAt( pInfo->_listPrerequisite, index );
            return true;
        }
        return false;
    }

    void Component::hashCombineState( Hasher& inoutBuilder ) const
    {
        const TypeInfo* pType = getCachedTypeInfo();
        if ( pType == nullptr )
            return;
        ReflectVisitParams params;
        params._roleMask    = ReflectVisitParams::PropertyRoleMask::makeRuntimeState();
        params._bIntoValues = SW_TRUE; // 구조체 칸 · 구조체 원소는 안쪽 칸으로 접는다
        const ReflectPropertyVisitor   propertyVisitor{ engine::EngineScopeUtil::getSubsystem<TypeRegistry>(), params };
        const GameObjectManager* const pManager = findManager();
        (void)propertyVisitor.visitProperties( *pType, static_cast<const void*>( this ), [&inoutBuilder, &propertyVisitor, pManager]( const ReflectVisitConstField& field )
        { return ComponentInternal::hashCombineField( inoutBuilder, propertyVisitor, field, pManager ); } );
    }

    Component::Component( GameObject& owner )
        : _owner{ owner }
        , _componentID{ 0 } // 붙을 때 매니저의 번호 공간이 준다(`GameObject::attachCreatedComponent`)
        , _pTypeInfo{ nullptr }
        , _pPoolEntry{ nullptr }
        , _bIsPendingDestroy{ false }
        , _tickGroup{ TickGroup::DuringPhysics }
        , _bCanEverTick{ SW_TRUE }
        , _bIsSceneComponent{ SW_FALSE }
        , _bHasBegunPlay{ SW_FALSE }
        , _bRegistered{ SW_FALSE }
        , _bPostLoadPending{ SW_FALSE }
        , _bStaged{ SW_FALSE }
        , _bTransient{ SW_FALSE }
        , _poolEntrySlot{ kNotInPoolEntry }
        , _subTicks{}
        , _tickInterval{}
    {
    }

    void Component::onBeginPlay()
    {
    }

    void Component::onEndPlay()
    {
    }

    void Component::dispatchRegister( GameObjectManager& manager )
    {
        if ( _bRegistered == SW_TRUE )
            return;
        _bRegistered = SW_TRUE;
        // 형식의 표시(`SW_REGISTERED_COMPONENT` 목록 · `PROPERTY( Interface )` 칸)대로 레지스트리에 저절로 오른다 — 손으로 올리는 길은 없다.
        manager.getComponentRegistry().addComponent( *this );
        onRegister( manager );
    }

    void Component::dispatchPostLoad()
    {
        _bPostLoadPending = SW_FALSE;
        onPostLoad();
    }

    void Component::dispatchUnregister( GameObjectManager& manager )
    {
        if ( _bRegistered == SW_FALSE )
            return;
        _bRegistered = SW_FALSE;
        manager.getComponentRegistry().removeComponent( *this ); // 먼저 내린다 — `onUnregister` 의 "남은 것이 없으면 시스템을 뗀다" 가 자신을 세지 않게
        onUnregister( manager );
    }

    void* Component::findInterfacePort( const TypeInfo* pInterface ) const
    {
        const TypeInfo* pType = getCachedTypeInfo();
        if ( pType == nullptr || pInterface == nullptr )
            return nullptr;
        const TypeInfo::InterfaceTable::Entry* pEntry = pType->getInterfaces().find( pInterface->_fullyQualifiedName );
        if ( pEntry == nullptr )
            return nullptr;
        // 리플렉트 형식은 기반 하나라 `this` 가 가장 파생된 형식의 시작이다(`TypeCastUtil::castTo` 와 같은 전제) — 오프셋은 그 시작에서 잰 값이다.
        return const_cast<uint8*>( reinterpret_cast<const uint8*>( this ) ) + pEntry->_portOffset;
    }

    void Component::dispatchBeginPlay()
    {
        if ( _bHasBegunPlay == SW_TRUE || isPendingDestroy() )
            return;
        _bHasBegunPlay = SW_TRUE;
        (void)ObjectValidation::reportEmptyRequired( *this ); // 코드로 붙인 컴포넌트는 로드의 필수 칸 검사를 지나지 않는다(배포는 빈 함수)
        onBeginPlay();
    }

    void Component::dispatchEndPlay()
    {
        if ( _bHasBegunPlay == SW_FALSE )
            return;
        _bHasBegunPlay = SW_FALSE;
        onEndPlay();
    }

    void Component::onTick( TickContext& /*context*/ )
    {
    }

    void Component::onSubTick( uint32 /*subTickID*/, TickContext& /*context*/ )
    {
    }

    SubTickHandle Component::registerSubTick( TickGroup group, uint32 subTickID, TickPhase phase, uint8 priority, Duration interval, SubTickThread thread )
    {
        if ( subTickID == 0 )
            return {};
        if ( Component::isValidTickGroup( group ) == false )
        {
            SW_LOG_WARNING_ID( "Component.SubTickAsksTick", "Sub-tick %# asks for tick group %#, which does not exist - not registered", subTickID, static_cast<uint32>( group ) );
            return {};
        }
        if ( interval < Duration::zero() )
        {
            SW_LOG_ERROR_ID( "Component.SubTickInterval", "Sub-tick %# asks for the interval %# s - an interval is 0 (every frame) or longer; not registered", subTickID, interval.toSeconds() );
            return {};
        }
        if ( priority > kMaxTickPriority )
        {
            SW_LOG_WARNING_ID( "Component.SubTickPriorityAbove", "Sub-tick %# priority %# is above %# - clamped (a priority must not cross into the next phase)", subTickID,
                               static_cast<uint32>( priority ), static_cast<uint32>( kMaxTickPriority ) );
            priority = kMaxTickPriority;
        }
        // 틱 중이면 목록 · 마스크 모두 틱 뒤로 — 핸들은 목록과 상관없이 정해지므로 바로 돌려준다(헤더 머리말).
        if ( deferIfStructureFrozen( Delegate<void( Component& )>( [group, subTickID, phase, priority, interval, thread]( Component& self )
        { self.registerSubTick( group, subTickID, phase, priority, interval, thread ); } ) ) )
            return makeTickHandle( subTickID );

        _subTicks.add( subTickID, group, phase, priority, interval, thread );
        markOwnerTickOrderDirty();
        return makeTickHandle( subTickID );
    }

    SubTickHandle Component::makeTickHandle( uint32 subTickID ) const
    {
        return SubTickHandle{ _componentID, subTickID, _owner.getObjectID() };
    }

    bool Component::unregisterSubTick( uint32 subTickID )
    {
        if ( subTickID == 0 )
            return false; // id 0 칸은 주 틱 선행 조건이다(`removeTickPrerequisite`)
        // 실행 여부는 바로 내린다 — 이번 틱의 남은 항목이 곧바로 건너뛴다(원자라 틱 중에 바꿔도 된다). 목록에서 빼는 것은 틱 뒤로.
        _subTicks.setRunnable( subTickID, false );
        if ( deferIfStructureFrozen( Delegate<void( Component& )>( [subTickID]( Component& self )
        { (void)self.unregisterSubTick( subTickID ); } ) ) )
            return true;

        const bool bRemoved = _subTicks.remove( subTickID );
        if ( bRemoved )
            markOwnerTickOrderDirty();
        return bRemoved;
    }

    bool Component::addTickPrerequisite( uint32 tickID, const SubTickHandle& prerequisiteHandle, TickPrerequisiteType type )
    {
        if ( prerequisiteHandle.isValid() == false )
            return false;
        if ( prerequisiteHandle._objectID == 0 )
        {
            SW_LOG_WARNING_ID( "Component.SubTickPrerequisiteNames",
                               "Tick %# (0 is the main tick) prerequisite names component %# without its object - take the handle after the component is added to an object", tickID,
                               prerequisiteHandle._componentID );
            return false;
        }

        // 자기 자신을 선행 조건으로 추가하지 못하게 한다
        if ( prerequisiteHandle._componentID == _componentID && prerequisiteHandle._subTickID == tickID )
            return false;
        if ( deferIfStructureFrozen( Delegate<void( Component& )>( [tickID, prerequisiteHandle, type]( Component& self )
        { (void)self.addTickPrerequisite( tickID, prerequisiteHandle, type ); } ) ) )
            return true;

        bool       bChanged  = false;
        const bool bAccepted = _subTicks.addPrerequisite( tickID, prerequisiteHandle, type, bChanged );
        if ( bChanged )
            markOwnerTickOrderDirty();
        return bAccepted;
    }

    bool Component::removeTickPrerequisite( uint32 tickID, const SubTickHandle& prerequisiteHandle )
    {
        if ( prerequisiteHandle.isValid() == false )
            return false;
        if ( deferIfStructureFrozen( Delegate<void( Component& )>( [tickID, prerequisiteHandle]( Component& self )
        { (void)self.removeTickPrerequisite( tickID, prerequisiteHandle ); } ) ) ) // 미룬 제거 — 그때 이미 빠졌으면 할 일이 없다
            return true;

        const bool bRemoved = _subTicks.removePrerequisite( tickID, prerequisiteHandle );
        if ( bRemoved )
            markOwnerTickOrderDirty();
        return bRemoved;
    }

    void Component::onDestroy()
    {
    }

    void Component::onPropertyChanged( PropertyName /*propertyName*/ )
    {
    }

    bool Component::readAnimatedValue( const string_view path, AnimatedValue& outValue ) const
    {
        const TypeInfo* pTypeInfo = getTypeInfo();
        return pTypeInfo != nullptr && AnimatedPropertyUtil::read( *pTypeInfo, this, path, outValue );
    }

    bool Component::writeAnimatedValue( const string_view path, const AnimatedValue& value )
    {
        const TypeInfo* pTypeInfo = getTypeInfo();
        hashed_string   rootName;
        if ( pTypeInfo == nullptr || AnimatedPropertyUtil::write( *pTypeInfo, this, path, value, rootName ) == false )
            return false;
        onPropertyChanged( PropertyName::fromData( rootName ) );
        return true;
    }

    void Component::setActive( bool bActive )
    {
        // 같은 값이면 아무것도 하지 않는다 — 메시는 알림마다 렌더 더티를 찍는다(인스펙터는 프레임마다 부를 수 있다).
        if ( _bActive.load( std::memory_order_relaxed ) == bActive )
            return;
        _bActive.store( bActive, std::memory_order_relaxed );
        onPropertyChanged( getActivePropertyName() );
    }

    const PropertyName& Component::getActivePropertyName()
    {
        return SW_PROPERTY_NAME( Component, _bActive );
    }

    void Component::setCanEverTick( bool bCanEverTick )
    {
        // 틱 중이면 틱 뒤로 — 이 비트는 다른 워커가 읽는 비트(`_bIsSceneComponent` · `_bHasBegunPlay`)와 한 바이트다.
        // 지금 값과 견주기 전에 미룬다: 앞서 미룬 반대 값(끄기 → 다시 켜기)이 큐에 있으면 지금 값과 같다고 버려 마지막 요청을 잃는다. 큐는 부른 순서대로 돈다.
        if ( deferIfStructureFrozen( Delegate<void( Component& )>( [bCanEverTick]( Component& self )
        { self.setCanEverTick( bCanEverTick ); } ) ) )
            return;
        const uint8 newValue = bCanEverTick ? SW_TRUE : SW_FALSE;
        if ( _bCanEverTick == newValue )
            return;
        _bCanEverTick = newValue;
        markOwnerTickOrderDirty();
    }

    void Component::markOwnerTickOrderDirty() const
    {
        GameObjectManager* const pManager = findOwnerManagerUnchecked();
        if ( pManager != nullptr )
            pManager->getTickRegistry().markObjectDirty( &_owner );
    }

    GameObjectManager* Component::findOwnerManagerUnchecked() const
    {
        return _owner.getMutableManager( GameObject::UncheckedManagerKey{} );
    }

    bool Component::deferIfStructureFrozen( Delegate<void( Component& )> func )
    {
        GameObjectManager* const pManager = findOwnerManagerUnchecked();
        if ( pManager == nullptr || pManager->isStructuralMutationFrozen() == false )
            return false;
        pManager->deferStructuralChange( getHandle(), std::move( func ) );
        return true;
    }

    sw::ComponentHandle Component::getHandle() const
    {
        return sw::ComponentHandle::makeOwned( _owner.getObjectID(), _componentID );
    }

    const GameObjectManager* Component::findManager() const
    {
        return _owner.getManager();
    }

    SceneComponent* Component::findOwnerScene() const
    {
        return _owner.getPrimarySceneComponent();
    }

    GameObjectManager* Component::findMutableManager() const
    {
        return _owner.getMutableManager();
    }

    const TypeInfo* Component::getTypeInfo() const
    {
        // 만들 때 받은 타입이다. 모듈이 내려가 타입이 묘비가 됐으면 없는 것으로 답한다. 기반의 타입을 파생의 답으로 내면 안 되므로
        // `findType<Component>()` 같은 폴백은 두지 않는다.
        return ( _pTypeInfo != nullptr && _pTypeInfo->isAlive() ) ? _pTypeInfo : nullptr;
    }

    hashed_string Component::getTypeName() const
    {
        const TypeInfo* pTypeInfo = getCachedTypeInfo();
        return ( pTypeInfo != nullptr ) ? pTypeInfo->_name : _componentName;
    }

    hashed_string Component::getOwnerName() const
    {
        return _owner.getName();
    }

    uint64 Component::getOwnerObjectID() const
    {
        return _owner.getObjectID();
    }

    bool Component::isActiveInHierarchy() const
    {
        if ( _bActive.load( std::memory_order_relaxed ) == false )
            return false;
        return _owner.isActiveInHierarchy();
    }

    void Component::recordSpawnedChild( GameObject& derived, SpawnedChildKey key ) const
    {
        GameObjectManager* const pManager = findOwnerManagerUnchecked();
        if ( pManager != nullptr )
            pManager->recordSpawnedChildKey( derived, *this, key );
    }

    GameObject* Component::spawnChild( string_view prefabPath, SpawnedChildKey key, const utf8* pInstanceName ) const
    {
        GameObjectManager* const pManager = findOwnerManagerUnchecked();
        if ( pManager == nullptr || prefabPath.empty() )
            return nullptr;
        GameObject* const pObject = PrefabCache::spawnInScene( *pManager, prefabPath, SpawnLifetime::Derived, pInstanceName );
        if ( pObject != nullptr )
            pManager->recordSpawnedChildKey( *pObject, *this, key );
        return pObject;
    }

    bool Component::hasRestoredDerivedState( SpawnedChildKey key ) const
    {
        const GameObjectManager* const pManager = findOwnerManagerUnchecked();
        return pManager != nullptr && pManager->getSpawnedChildren().hasRestoredState( getHandle(), key );
    }
} // namespace sw
