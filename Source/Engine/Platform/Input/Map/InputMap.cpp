#include "pch.h"

#include "Engine/Platform/Input/Map/InputMap.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/ActionBinding.h"
#include "Engine/Platform/Input/RawInputEvent.h"

/**
 * @file InputMap.cpp
 * @brief 입력 맵의 실행 쪽입니다 — 정의 끼우기(묶음 읽기 · 갈아 끼우기 · 상태 맞추기), 켜진 레이어까지 보는 재배치, 평가기(매 프레임 update 상태 머신)와 상태 조회를 구현합니다.
 *
 * 정의의 편집 · 조회 · 글 읽기 · 쓰기와 레이어 스택은 InputMapDef.cpp, 바인딩 종류 표(`BindingTypes`)는 ActionBinding.cpp 다.
 * 맵이 들고 있거나 맵을 읽는 협력 클래스 — 앞의 둘(InputMap::ActionBuffer · InputMap::AccessibilitySettings)은 이 파일 끝에 정의가 있다.
 *  - InputMap::ActionBuffer: 선입력 버퍼링과 격투 게임식 커맨드 시퀀스, 패턴 판정(맵이 들고 프레임마다 진행).
 *  - InputGlyphResolver: 액션을 UI 프롬프트 문자열("[ E ]" 등)로 바꾸는 글리프 조회(상태 없음).
 *  - InputMap::AccessibilitySettings: 감도 · 축 반전 · 데드존 · 토글 액션(맵이 들고, 맵을 다시 읽어도 남는다).
 *  - InputRemapSerializer: 플레이어 리매핑 파일(`<UserBindings>`)의 쓰기 · 읽기. 두 형식이 함께 쓰는 `<action>` 원소 읽기 · 쓰기는 InputMapXML(스키마 InputMapParams.h).
 */

namespace sw
{
    /** @brief 한 프레임 동안 액션 하나의 바인딩들을 합산한 값입니다. */
    struct InputMap::ActionFrameAccum
    {
        bool    _bAnyDown{ false };
        bool    _bAnyPressed{ false };
        bool    _bAnyReleased{ false };
        bool    _bAnyTriggered{ false };
        bool    _bAnyHoldReached{ false }; ///< 어떤 바인딩이든 자기 홀드 시간을 채웠는지입니다.
        float32 _maxHold{ 0.0f };
        float2  _totalValue{ 0.0f, 0.0f };
        float2  _relativeValue{ 0.0f, 0.0f }; ///< 마우스 이동량입니다. 묶지 않습니다.
    };

    namespace
    {
        /**
         * @struct VirtualJoystick
         * @brief 마우스 드래그나 터치 기반 가상 조이스틱(`BindingType::VirtualJoystick2D`)의 2D 축 계산입니다. 앵커 중심점, 현재 위치, 반경, 데드존으로 정규화된 2D 벡터를 구합니다.
         * @details 반경 · 데드존은 바인딩(`<virtualJoystick>`)이 정한다. 여기에 기본값을 두면 바인딩이 적지 않은 값을 코드가 채운다.
         */
        struct VirtualJoystick final
        {
            /** @brief 현재 위치를 [-1.0, 1.0] 범위의 2D 축 벡터로 바꿉니다. @p radius(픽셀)는 0 보다 커야 합니다(`InputMapDef::bindVirtualJoystick2D` 가 검사한다). */
            static float2 computeVector( const float2 anchor, const float2 currentPosition, const float32 radius, const float32 deadzone, const float32 outerDeadzone ) noexcept
            {
                const float2  offset{ ( currentPosition._x - anchor._x ) / radius, ( currentPosition._y - anchor._y ) / radius };
                const float32 maxRadius = ( outerDeadzone > deadzone ) ? outerDeadzone : 1.0f;
                return StickDeadzone::applyRadialDeadzone( offset, deadzone, maxRadius, 1.0f );
            }
        };

        struct InputMapInternal
        {
            /**
             * @brief 다시 잡으려는 슬롯과 겹치는 이 바인딩의 슬롯 번호입니다. 겹치지 않으면 없음입니다.
             * @details 키 하나로 다시 잡는 슬롯이 있는 종류(단일 슬롯, Chord 의 방아쇠, Shortcut)는 그 슬롯만 본다. Chord 의 수식 키(Ctrl)는
             *          다른 액션이 단독으로 써도 겹침이 아니다. 그런 슬롯이 없는 합성 축과 2D 합성은 키를 점유하는 모든 슬롯을 본다(그 부분이 맞바뀌거나 비워진다).
             */
            [[nodiscard]] static optional<uint32> findConflictingSlot( const ActionBinding& binding, const InputKey& slot )
            {
                if ( const optional<uint32> rebindSlot = BindingTypes::findRebindSlotIndex( binding._type ) )
                {
                    if ( binding._arrSlot[*rebindSlot] == slot )
                        return *rebindSlot;
                    return nullopt;
                }
                const uint32 slotCount = BindingTypes::getConflictSlotCount( binding._type );
                for ( uint32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
                {
                    if ( binding._arrSlot[slotIndex] == slot )
                        return slotIndex;
                }
                return nullopt;
            }

            /** @brief 키 하나로 다시 잡을 슬롯 번호입니다. 종류가 키 하나로 못 바꾸거나 `slot` 을 담지 못하면 알리고 nullopt 를 줍니다. */
            [[nodiscard]] static optional<uint32> findRebindTargetSlot( const hashed_string& action, uint32 bindIndex, const ActionBinding& binding, const InputKey& slot )
            {
                optional<uint32> foundSlotIndex = BindingTypes::findRebindSlotIndex( binding._type );
                if ( foundSlotIndex.has_value() == false )
                {
                    SW_LOG_WARNING_ID( "InputMap.RebindBindingBindingOne", "rebind: binding %# of '%#' is a '%#' binding - one key cannot replace it (bind it again, or edit its parts)", bindIndex,
                                       action.c_str(), BindingTypes::toName( binding._type ) );
                    return nullopt;
                }
                if ( BindingTypes::canHoldSlot( binding._type, slot ) == false )
                {
                    SW_LOG_WARNING_ID( "InputMap.RebindSlotWrongDevice", "rebind: '%#' 의 바인딩 %# 은 '%#' 종류라 '%#' 를 담지 못한다 - 바꾸지 않는다", action.c_str(), bindIndex, BindingTypes::toName( binding._type ),
                                       InputKey::toText( slot ).c_str() );
                    return nullopt;
                }
                return foundSlotIndex;
            }

            static void logEmptySourceList()
            {
                SW_LOG_ERROR_ID( "InputMap.BundleEmpty", "InputMap: a bundle needs at least one map" );
            }

            /** @brief 축마다 따로 데드존을 적용합니다(Axial). */
            static float32 applyAxialDeadzone( float32 rawAxis, float32 inDeadzone, float32 outDeadzone, float32 responseExponent )
            {
                return ( rawAxis > 0.0f ? 1.0f : -1.0f ) * StickDeadzone::shapeMagnitude( MathUtil::abs( rawAxis ), inDeadzone, outDeadzone, responseExponent );
            }
        };
    } // namespace

    InputMap::InputMap()
        : _pInput{ nullptr }
        , _def{}
        , _layerStack{}
        , _listActionState{}
        , _pLoadedSourceList{}
        , _syncedRevision{ 0 }
        , _bindingRevision{ 0 }
        , _lastGeneration{ kRemovedGeneration }
        , _actionBuffer{}
        , _accessibility{}
        , _pAccessibilitySource{ nullptr }
        , _lastDeltaSeconds{ 0.0f }
        , _userDevices{}
        , _bSuppressBaseActionOnChord{ SW_TRUE }
        , _bKeyboardFocusIgnored{ SW_FALSE }
        , _bReadsToolKeyboard{ SW_FALSE }
        , _bReadsToolShortcut{ SW_FALSE }
        , _reservedFlags{ 0 }
        , _listPendingDispatch{}
    {
    }

    // ------------------------------------------------------------------------------
    // 정의 끼우기 · 상태 맞추기
    // ------------------------------------------------------------------------------
    void InputMap::setDef( InputMapDef def )
    {
        _def = std::move( def );
        _listActionState.clear(); // 액션마다 새 세대를 받는다 — 앞 정의의 핸들이 살아나지 않는다
        syncActionStates();
        _actionBuffer.clear();
        _lastDeltaSeconds = 0.0f;
    }

    void InputMap::clear()
    {
        setDef( InputMapDef{} );
    }

    void InputMap::finishDefEdit()
    {
        if ( _syncedRevision != _def.getRevision() )
            syncActionStates();
    }

    void InputMap::syncActionStates()
    {
        _syncedRevision = _def.getRevision();
        ++_bindingRevision;
        const vector<InputMapDef::ActionDef>& listAction = _def.getActions();
        while ( _listActionState.size() < listAction.size() )
        {
            _listActionState.emplace_back()._generation = ++_lastGeneration;
        }
        for ( size_t index = 0; index < listAction.size(); ++index )
        {
            const InputMapDef::ActionDef& action = listAction[index];
            ActionState&                  state  = _listActionState[index];
            if ( action._name.empty() )
                state._generation = kRemovedGeneration; // 콜백은 두어도 불리지 않는다 — 콜백이 제 액션을 지울 수 있어 여기서 없애지 않는다

            vector<BindingState> listBinding;
            listBinding.reserve( action._listBinding.size() );
            for ( const InputMapDef::BindingDef& bindingDef : action._listBinding )
            {
                const BindingState* pKept = VectorUtil::findBy<&BindingState::_revision>( state._listBinding, bindingDef._revision );
                listBinding.push_back( pKept != nullptr ? *pKept : BindingState{ bindingDef._revision, makeBindingState( bindingDef._binding ) } );
            }
            state._listBinding = std::move( listBinding );
        }
    }

    // ------------------------------------------------------------------------------
    // 읽기 — 늘 따로 둔 정의에 읽고, 통과한 것만 끼운다(언리얼 재가져오기가 실패하면 옛 에셋을 두는 꼴)
    // ------------------------------------------------------------------------------
    bool InputMap::loadFromAsset( const AssetID& assetID )
    {
        InputMapDef loaded;
        return loaded.appendFromAsset( assetID ) && applyLoadedDef( std::move( loaded ), assetID.view() );
    }

    bool InputMap::loadFromDetachedText( string_view xmlText, string_view sourceAssetPath )
    {
        InputMapDef loaded;
        return loaded.appendFromDetachedText( xmlText, sourceAssetPath ) && applyLoadedDef( std::move( loaded ), sourceAssetPath );
    }

    bool InputMap::applyLoadedDef( InputMapDef&& loaded, string_view sourceName )
    {
        // 가상 커서가 마우스로 바꾸는 스틱 · 버튼을 액션에 따로 묶으면 한 입력이 두 입력이 된다 — 읽기를 실패로 돌려 데이터를 고치게 한다.
        if ( loaded.countVirtualCursorConflicts( sourceName, _layerStack ) > 0 )
            return false;
        setDef( std::move( loaded ) );
        return true;
    }

    bool InputMap::appendMap( const InputMap& added )
    {
        string text;
        if ( added._def.getSourceCount() != 1 || added._def.writeSourceText( 0, text ) == false )
            return false;
        InputMapDef   extended = _def;
        const string& source   = added._def.getSourceAssetPath( 0 );
        const bool    bUsable  = extended.appendFromDetachedText( text, source ) && extended.countVirtualCursorConflicts( source, _layerStack ) == 0 && extended.countLastSourceInputConflicts( source ) == 0;
        if ( bUsable == false )
            return false;
        _def = std::move( extended ); // 앞 액션의 번호 · 바인딩 번호가 그대로라 콜백과 눌림 상태가 이어진다
        finishDefEdit();
        return true;
    }

    bool InputMap::loadSources( const vector<AssetID>& listAsset )
    {
        if ( listAsset.empty() )
        {
            InputMapInternal::logEmptySourceList();
            clear();
            return false;
        }
        // 같은 묶음이고 읽은 파일이 그대로면 지난번 정의를 베낀다 — 파일 읽기 · 파싱 · 겹침 검사(바인딩 수의 제곱)를 다시 하지 않는다.
        const CacheStatsHandle stats           = CacheStats::getOrCreate( kSourceListCacheName );
        const bool             bSameSourceList = _pLoadedSourceList != nullptr && _pLoadedSourceList->_listAsset == listAsset;
        if ( bSameSourceList && _pLoadedSourceList->_digest.isCurrent() )
        {
            stats.recordHit();
            AssetReadTrace::replay( _pLoadedSourceList->_digest ); // 바깥 기록은 이 맵이 기댄 파일을 그대로 안다
            setDef( _pLoadedSourceList->_def );
            return true;
        }
        stats.recordMiss();
        AssetReadTrace trace;
        InputMapDef    loaded;
        bool           bRead = true;
        for ( size_t index = 0; index < listAsset.size() && bRead; ++index )
        {
            bRead = loaded.appendFromAsset( listAsset[index] );
        }
        if ( applySourceList( std::move( loaded ), bRead, listAsset.back().view() ) == false )
            return false;
        const shared_ptr<LoadedSourceList> pLoaded = make_shared<LoadedSourceList>();
        pLoaded->_listAsset                        = listAsset;
        pLoaded->_digest                           = trace.makeDigest();
        pLoaded->_def                              = _def;
        _pLoadedSourceList                         = pLoaded;
        return true;
    }

    bool InputMap::loadSourceTexts( const vector<InputMapSourceText>& listSource )
    {
        if ( listSource.empty() )
        {
            InputMapInternal::logEmptySourceList();
            clear();
            return false;
        }
        InputMapDef loaded;
        bool        bRead = true;
        for ( size_t index = 0; index < listSource.size() && bRead; ++index )
        {
            bRead = loaded.appendFromDetachedText( listSource[index]._text, listSource[index]._assetPath );
        }
        return applySourceList( std::move( loaded ), bRead, listSource.back()._assetPath );
    }

    bool InputMap::applySourceList( InputMapDef&& loaded, bool bRead, string_view sourceName )
    {
        // 뒤 파일의 `virtualCursor` 는 앞 파일의 바인딩과도 겹칠 수 있고, 앞 파일끼리의 겹침은 뒤 파일이 풀 수 있다 — 검사는 다 읽은 정의에 한 번 한다.
        const bool bUsable = bRead && loaded.countVirtualCursorConflicts( sourceName, _layerStack ) == 0 && loaded.countAllSameLayerInputConflicts( sourceName ) == 0 &&
                             loaded.countUnknownHoldActions( sourceName ) == 0;
        if ( bUsable == false )
        {
            SW_LOG_ERROR_ID( "InputMap.BundleRejected", "InputMap: the bundle ending in %# was rejected (listed above) - no actions are bound", sourceName );
            clear();
            return false;
        }
        setDef( std::move( loaded ) );
        return true;
    }

    Subscription InputMap::bindActionCallback( const hashed_string& action, const ActionCallbackDelegate& callback )
    {
        if ( action.empty() || callback.isBound() == false )
            return {};
        editDef()->createAction( action );
        return _listActionState[*_def.findActionIndex( action )]._onTriggered.add( callback ); // 바로 위에서 만들었다
    }

    Subscription InputMap::pushLayer( const hashed_string& layer, bool bBlockLower )
    {
        editDef()->registerLayer( layer, 0, false );
        return _layerStack.push( layer, bBlockLower );
    }

    // ------------------------------------------------------------------------------
    // 켜진 레이어까지 보는 재배치
    // ------------------------------------------------------------------------------
    bool InputMap::rebindSlot( const hashed_string& action, InputKey slot, uint32 bindIndex )
    {
        const ActionBinding* pBinding = _def.getBinding( action, bindIndex );
        if ( pBinding == nullptr )
            return false;

        // 종류는 그대로 두고 그 종류에서 키가 들어가는 슬롯만 바꾼다(`rebindSlot` 설명 참고). 단일 키로 바꾸면 수식 키와 축이 사라진다.
        const optional<uint32> foundSlotIndex = InputMapInternal::findRebindTargetSlot( action, bindIndex, *pBinding, slot );
        if ( foundSlotIndex.has_value() == false )
            return false;
        // 맵 읽기와 같은 검사 — 가상 커서가 마우스로 바꾸는 스틱 · 버튼으로는 다시 묶지 않는다(사용자 설정의 키 바인딩도 이 길이다).
        ActionBinding candidate             = *pBinding;
        candidate._arrSlot[*foundSlotIndex] = slot;
        return _def.reportVirtualCursorConflict( "rebind", action, candidate, _layerStack ) == false && editDef()->setCurrentBinding( action, bindIndex, candidate );
    }

    bool InputMap::rebindWithResolution( const hashed_string& action, InputKey newSlot, ConflictResolution strategy, uint32 bindIndex )
    {
        const ActionBinding* pTarget = _def.getBinding( action, bindIndex );
        if ( pTarget == nullptr )
            return false;

        // 대상의 어느 슬롯을 바꾸는지는 `rebindSlot` 과 같은 규칙이다(Chord 는 방아쇠, 키 하나로 못 바꾸는 종류는 거절). 늘 0 번에 쓰면
        // Chord 의 수식 키를 덮어쓰고, 겹침도 다른 액션의 0 번 슬롯만 보면 Chord 의 방아쇠나 축의 양의 키와 겹쳐도 알 수 없다.
        const optional<uint32> targetSlot = InputMapInternal::findRebindTargetSlot( action, bindIndex, *pTarget, newSlot );
        if ( targetSlot.has_value() == false )
            return false;
        const InputKey oldSlot          = pTarget->_arrSlot[*targetSlot];
        ActionBinding  candidate        = *pTarget;
        candidate._arrSlot[*targetSlot] = newSlot;
        if ( _def.reportVirtualCursorConflict( "rebind", action, candidate, _layerStack ) )
            return false;

        const InputMapDef::ActionDef* pConflict            = nullptr;
        uint32                        conflictingBindIndex = 0;
        optional<uint32>              conflictingSlot{};
        // 겹치는 상대가 여럿이면 어느 것을 바꿀지가 해시 순서에 따라 달라지지 않게 액션을 만든 순서로 훑는다.
        for ( const InputMapDef::ActionDef& other : _def.getActions() )
        {
            const uint32 otherCount = other._name == action ? 0 : static_cast<uint32>( other._listBinding.size() );
            for ( uint32 otherIndex = 0; otherIndex < otherCount && pConflict == nullptr; ++otherIndex )
            {
                const ActionBinding& otherBinding = other._listBinding[otherIndex]._binding;
                if ( otherBinding._layer != candidate._layer )
                    continue;
                conflictingSlot = InputMapInternal::findConflictingSlot( otherBinding, newSlot );
                if ( conflictingSlot.has_value() == false )
                    continue;
                pConflict            = &other;
                conflictingBindIndex = otherIndex;
            }
            if ( pConflict != nullptr )
                break;
        }
        const ScopedDefEdit edit = editDef();
        if ( pConflict == nullptr )
            return edit->setCurrentBinding( action, bindIndex, candidate );

        const hashed_string conflictingAction = pConflict->_name; // 아래 편집이 액션 줄을 바꾼다
        if ( strategy == ConflictResolution::AddSecondary )
        {
            candidate._name = {}; // 이름은 처음 바인딩의 것이다 — 한 액션 안에서 겹치지 않는다
            edit->addBinding( action, _def.findAction( action )->_valueType, candidate );
            return true;
        }
        if ( strategy == ConflictResolution::Override )
        {
            // 상대 바인딩을 통째로 지운다. 슬롯만 비우면 `Unknown` 이 저장되어 다음 읽기가 맵 전체를 거절한다(`InputMapDef::removeBinding`).
            return edit->removeBinding( conflictingAction, conflictingBindIndex ) && edit->setCurrentBinding( action, bindIndex, candidate );
        }
        // 맞바꿀 상대가 키보드만 받는 종류(2D 합성 · 조합 키)면 옛 슬롯이 패드 버튼일 때 그 종류가 담지 못한다.
        ActionBinding conflict = pConflict->_listBinding[conflictingBindIndex]._binding;
        if ( BindingTypes::canHoldSlot( conflict._type, oldSlot ) == false )
        {
            SW_LOG_WARNING_ID( "InputMap.RebindSwapWrongDevice", "rebind: '%#' 의 '%#' 바인딩은 '%#' 를 담지 못해 '%#' 와 맞바꾸지 않는다", conflictingAction.c_str(),
                               BindingTypes::toName( conflict._type ), InputKey::toText( oldSlot ).c_str(), action.c_str() );
            return false;
        }
        conflict._arrSlot[*conflictingSlot] = oldSlot;
        return edit->setCurrentBinding( conflictingAction, conflictingBindIndex, conflict ) && edit->setCurrentBinding( action, bindIndex, candidate );
    }

    bool InputMap::hasBindingConflict( const InputKey& slot, const hashed_string& layer, string& outConflictingAction ) const
    {
        // 만든 순서로 훑어 알리는 상대가 해시 순서에 따라 바뀌지 않게 한다(`rebindWithResolution` 과 같다).
        for ( const InputMapDef::ActionDef& action : _def.getActions() )
        {
            for ( const InputMapDef::BindingDef& bindingDef : action._listBinding )
            {
                const ActionBinding& binding = bindingDef._binding;
                if ( _layerStack.canLayersFireTogether( binding._layer, layer, _def ) == false )
                    continue;

                // 슬롯 수는 테이블에서 가져온다(새 종류가 충돌 검사에서 빠지지 않게).
                const uint32 slotCount = BindingTypes::getConflictSlotCount( binding._type );

                for ( uint32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
                {
                    if ( binding._arrSlot[slotIndex] == slot )
                    {
                        outConflictingAction = action._name.c_str();
                        return true;
                    }
                }
            }
        }
        return false;
    }

    uint32 InputMap::applyUserBindings( const InputMapDef& source, string_view sourceName )
    {
        uint32              skippedCount = 0;
        const ScopedDefEdit edit         = editDef();
        for ( const InputMapDef::ActionDef& read : source.getActions() )
        {
            const hashed_string&          action  = read._name;
            const InputMapDef::ActionDef* pTarget = _def.findAction( action );
            // 바인딩 번호로 기본 바인딩과 짝지으므로 수가 같아야 한다. 에셋에서 바인딩을 더하거나 지웠으면 그 액션의 재배치는 낡았다.
            const bool bSameShape = pTarget != nullptr && pTarget->_valueType == read._valueType && pTarget->_listBinding.size() == read._listBinding.size();
            if ( bSameShape == false )
            {
                SW_LOG_WARNING_ID( "InputMap.UserBindingsStale", "사용자 바인딩 '%#': 액션 '%#' 이 맵에 없거나 값 종류 · 바인딩 수가 다르다 - 그 액션은 기본 바인딩으로 둔다", sourceName,
                                   action.c_str() );
                ++skippedCount;
                continue;
            }
            bool bUsable = true;
            for ( size_t bindIndex = 0; bindIndex < read._listBinding.size() && bUsable; ++bindIndex )
            {
                const ActionBinding& candidate = read._listBinding[bindIndex]._binding;
                if ( _def.hasLayer( candidate._layer ) == false )
                {
                    SW_LOG_WARNING_ID( "InputMap.UserBindingsUnknownLayer", "사용자 바인딩 '%#': 액션 '%#' 이 맵에 없는 레이어 '%#' 를 적었다 - 그 액션은 기본 바인딩으로 둔다", sourceName,
                                       action.c_str(), candidate._layer.c_str() );
                    bUsable = false;
                }
                else if ( _def.reportVirtualCursorConflict( sourceName, action, candidate, _layerStack ) )
                {
                    bUsable = false;
                }
            }
            if ( bUsable == false )
            {
                ++skippedCount;
                continue;
            }
            for ( uint32 bindIndex = 0; bindIndex < static_cast<uint32>( read._listBinding.size() ); ++bindIndex )
            {
                (void)edit->setCurrentBinding( action, bindIndex, read._listBinding[bindIndex]._binding ); // 바인딩 · 레이어는 위에서 봤다
            }
        }
        return skippedCount;
    }

    /** @brief 입력 맵 에셋 종류와 그 공유 캐시입니다(스키마 테스트 · 종류 판정도 이 줄로 파일을 가르고 읽는다). */
    SW_SHARED_ASSET_CACHE( InputMap, InputMap, InputMap::kAssetType.withLoader( AssetTypeLoader::of<InputMap>() ) );

    // ------------------------------------------------------------------------------
    // 평가기 · 상태 조회 — update() 가 매 프레임 도는 상태 머신
    // ------------------------------------------------------------------------------
    // 값 질의도 `update` 가 저장한 프레임 값을 읽는다. 바인딩을 다시 평가하면 같은 값의 계산 경로가 둘이 된다.
    float32 InputMap::getAxis1D( const hashed_string& action ) const
    {
        return getVector2D( getActionHandle( action ) )._x;
    }

    float2 InputMap::getVector2D( const hashed_string& action ) const
    {
        return getVector2D( getActionHandle( action ) );
    }

    bool InputMap::isActionToggled( const hashed_string& action ) const
    {
        const ActionState* pState = findActionState( action );
        return pState != nullptr && pState->_frame._bToggleState == SW_TRUE;
    }

    // 이름 질의는 핸들 질의로 넘긴다.
    bool InputMap::wasActionTriggered( const hashed_string& action ) const
    {
        return wasActionTriggered( getActionHandle( action ) );
    }

    bool InputMap::isActionDown( const hashed_string& action ) const
    {
        return isActionHandleDown( getActionHandle( action ) );
    }

    ActionHandle InputMap::getActionHandle( const hashed_string& action ) const
    {
        const optional<uint32> index = _def.findActionIndex( action );
        return index.has_value() ? ActionHandle{ *index, _listActionState[*index]._generation } : ActionHandle{};
    }

    const InputMap::ActionState* InputMap::findActionState( const hashed_string& action ) const
    {
        return getStateFromHandle( getActionHandle( action ) );
    }

    const InputMap::ActionState* InputMap::getStateFromHandle( ActionHandle handle ) const
    {
        const bool bAlive = handle._index < _listActionState.size() && handle._generation != kRemovedGeneration && _listActionState[handle._index]._generation == handle._generation;
        return bAlive ? &_listActionState[handle._index] : nullptr;
    }

    bool InputMap::wasActionTriggered( ActionHandle handle ) const
    {
        const ActionState* pState = getStateFromHandle( handle );
        return pState != nullptr && pState->_frame._bTriggered == SW_TRUE;
    }

    bool InputMap::isActionHandleDown( ActionHandle handle ) const
    {
        const ActionState* pState = getStateFromHandle( handle );
        return pState != nullptr && pState->_frame._bDown == SW_TRUE;
    }

    bool InputMap::wasActionPressed( const hashed_string& action ) const
    {
        return wasActionPressed( getActionHandle( action ) );
    }

    bool InputMap::wasActionPressed( ActionHandle handle ) const
    {
        const ActionState* pState = getStateFromHandle( handle );
        return pState != nullptr && pState->_frame._bPressed == SW_TRUE;
    }

    bool InputMap::tryGetActionPressInstant( ActionHandle handle, InputPressInstant& outInstant ) const
    {
        const ActionState* pState      = getStateFromHandle( handle );
        const bool         bNotPressed = pState == nullptr || pState->_frame._bPressed == SW_FALSE || _pInput == nullptr;
        if ( bNotPressed )
            return false;
        bool                                   bFound      = false;
        const vector<InputMapDef::BindingDef>& listBinding = _def.getActions()[handle._index]._listBinding;
        for ( size_t bindIndex = 0; bindIndex < listBinding.size(); ++bindIndex )
        {
            if ( pState->_listBinding[bindIndex]._state._bPressed == SW_FALSE )
                continue;
            const ActionBinding& binding = listBinding[bindIndex]._binding;
            // 바인딩이 완성된 순간 — 단일 슬롯은 그 슬롯, 조합 키(수정자 + 트리거)·단축키는 이번 프레임에 눌린 슬롯 중 늦은 것이다.
            const uint32      slotCount     = BindingTypes::find( binding._type )->_pressSlotCount; // 맵의 바인딩은 표의 종류다
            bool              bBindingFound = false;
            InputPressInstant bindingInstant{};
            for ( uint32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
            {
                InputPressInstant        slotInstant{};
                const optional<InputKey> userSlot = findUserSlot( binding._arrSlot[slotIndex] );
                if ( userSlot.has_value() == false || _pInput->tryGetPressInstant( *userSlot, slotInstant ) == false )
                    continue;
                if ( bBindingFound == false || slotInstant._frameFraction > bindingInstant._frameFraction )
                    bindingInstant = slotInstant;
                bBindingFound = true;
            }
            if ( bBindingFound == false )
                continue;
            if ( bFound == false || bindingInstant._frameFraction < outInstant._frameFraction )
                outInstant = bindingInstant;
            bFound = true;
        }
        return bFound;
    }

    bool InputMap::wasActionReleased( const hashed_string& action ) const
    {
        return wasActionReleased( getActionHandle( action ) );
    }

    bool InputMap::wasActionReleased( ActionHandle handle ) const
    {
        const ActionState* pState = getStateFromHandle( handle );
        return pState != nullptr && pState->_frame._bReleased == SW_TRUE;
    }

    float32 InputMap::getActionHeldSeconds( const hashed_string& action ) const
    {
        return getActionHeldSeconds( getActionHandle( action ) );
    }

    float32 InputMap::getActionHeldSeconds( ActionHandle handle ) const
    {
        const ActionState* pState = getStateFromHandle( handle );
        return pState != nullptr ? pState->_frame._heldSeconds : 0.0f;
    }

    float2 InputMap::getVector2D( ActionHandle handle ) const
    {
        const ActionState* pState = getStateFromHandle( handle );
        return pState != nullptr ? pState->_frame._currentValue : float2{ 0.0f, 0.0f };
    }

    ActionPhase InputMap::getActionPhase( const hashed_string& action ) const
    {
        return getActionPhase( getActionHandle( action ) );
    }

    ActionPhase InputMap::getActionPhase( ActionHandle handle ) const
    {
        const ActionState* pState = getStateFromHandle( handle );
        return pState != nullptr ? pState->_frame._currentPhase : ActionPhase::None;
    }

    void InputMap::update( float32 deltaSeconds )
    {
        _lastDeltaSeconds = deltaSeconds;

        _actionBuffer.update( deltaSeconds ); // 선입력 만료 · 오래된 커맨드 이력 정리

        if ( _pInput == nullptr )
            return;

        const int2 currentMousePosition = _pInput->getMousePosition();

        // 평가를 모두 마친 뒤 콜백을 부른다. 콜백이 액션을 만들거나 지우면(`bind*` · `removeAction`) 평가가 훑던 목록이 바뀌기 때문이다.
        // 순서는 액션 목록(파일 순서)이라 해시 순서와 달리 실행마다 같다. 목록을 지역으로 옮겨 두어 콜백이 `update` 를 다시 불러도 이 순회는 그대로다.
        // 순서는 액션 목록(만든 순서)이라 실행마다 같다. 목록을 지역으로 옮겨 두어 콜백이 `update` 를 다시 불러도 이 순회는 그대로다.
        vector<PendingDispatch> listDispatch = std::move( _listPendingDispatch );
        listDispatch.clear();
        const vector<InputMapDef::ActionDef>& listAction = _def.getActions();
        for ( uint32 index = 0; index < static_cast<uint32>( listAction.size() ); ++index )
        {
            const InputMapDef::ActionDef& action = listAction[index];
            if ( action._name.empty() )
                continue; // 지운 액션의 칸
            ActionState&      state = _listActionState[index];
            ActionFrameState& frame = state._frame;

            ActionFrameAccum accum{};
            for ( size_t bindIndex = 0; bindIndex < action._listBinding.size(); ++bindIndex )
            {
                updateBinding( action._listBinding[bindIndex]._binding, state._listBinding[bindIndex]._state, deltaSeconds, currentMousePosition, accum );
            }

            const bool bPreviousDown = frame._bDown == SW_TRUE;
            frame._bDown             = accum._bAnyDown ? SW_TRUE : SW_FALSE;
            frame._bPressed          = accum._bAnyPressed ? SW_TRUE : SW_FALSE;
            frame._bReleased         = accum._bAnyReleased ? SW_TRUE : SW_FALSE;
            frame._bTriggered        = accum._bAnyTriggered ? SW_TRUE : SW_FALSE;
            frame._heldSeconds       = accum._maxHold;

            // 모디파이어를 적용한다(축 반전, 클램핑 또는 원형 정규화 — 마우스 이동량은 빼고).
            frame._currentValue = composeActionValue( accum._totalValue, accum._relativeValue );

            advanceActionPhase( frame, bPreviousDown, accum._bAnyHoldReached );

            // 접근성 토글 — 누른 프레임이나 켜진 동안만 목록을 본다. 토글에서 빠진 액션은 꺼진다.
            const bool bToggleCandidate = frame._bPressed == SW_TRUE || frame._bToggleState == SW_TRUE;
            if ( bToggleCandidate && getAccessibilitySettings().isToggleAction( action._name ) == false )
                frame._bToggleState = SW_FALSE;
            else if ( frame._bPressed == SW_TRUE )
                frame._bToggleState = ( frame._bToggleState == SW_TRUE ) ? SW_FALSE : SW_TRUE;

            if ( frame._bTriggered == SW_FALSE )
                continue;
            _actionBuffer.recordTriggered( action._name );
            listDispatch.push_back( PendingDispatch{ index, state._generation } );
        }

        for ( const PendingDispatch& dispatch : listDispatch )
        {
            // 앞 콜백이 지웠거나(세대가 바뀜) 맵을 갈아 끼웠으면 건너뛴다
            if ( dispatch._index < _listActionState.size() && _listActionState[dispatch._index]._generation == dispatch._generation )
                _listActionState[dispatch._index]._onTriggered.broadcast();
        }
        _listPendingDispatch = std::move( listDispatch );
    }

    void InputMap::hideFrameEdges()
    {
        for ( ActionState& state : _listActionState )
        {
            state._hiddenFrame = state._frame;
        }
        update( 0.0f );
    }

    void InputMap::restoreFrameEdges()
    {
        for ( ActionState& state : _listActionState )
        {
            state._frame = state._hiddenFrame;
        }
    }

    void InputMap::updateBinding( const ActionBinding& binding, InputBindingState& state, float32 deltaSeconds, const int2& mousePosition, ActionFrameAccum& accum ) const
    {
        // 꺼진 레이어의 바인딩이나 콘솔이 가린 키도 장치를 읽어 눌림을 추적한다. 다시 보이는 프레임에 이미 눌려 있던 입력을 새 누름으로 읽지 않기 위해서다(`InputTriggerEvaluator::advance`).
        const bool bLayerActive = _layerStack.isLayerActive( _def.getLayers()[binding._cachedLayerIndex], _def );
        float2     deviceValue{ 0.0f, 0.0f };
        float2     bindingValue{ 0.0f, 0.0f };
        const bool bPhysicalDown = evaluateBindingDown( binding, state, deviceValue, SlotRead::Device );
        const bool bRawDown      = bLayerActive && evaluateBindingDown( binding, state, bindingValue, SlotRead::Game );
        if ( binding._bNegate )
        {
            bindingValue._x = -bindingValue._x;
            bindingValue._y = -bindingValue._y;
        }
        InputTriggerEvaluator::BindingSample sample;
        sample._mousePosition = mousePosition;
        sample._bDown         = bRawDown;
        sample._bPhysicalDown = bPhysicalDown;
        // 장치는 눌려 있는데 레이어가 켜진 게임이 안 눌림으로 보면 콘솔 · 포커스가 눌린 키를 가린 것이다.
        sample._bLive = bLayerActive && ( bPhysicalDown == false || bRawDown );
        // 문턱은 엔진 설정에서 온 서비스의 것이다(`update` 는 서비스가 붙은 맵만 여기까지 온다).
        const InputTriggerEvaluator& rules = _pInput->getTriggerRules();
        rules.advance( binding, state, deltaSeconds, sample );

        if ( state._bDown == SW_TRUE )
            accum._bAnyDown = true;
        if ( state._bPressed == SW_TRUE )
            accum._bAnyPressed = true;
        if ( state._bReleased == SW_TRUE )
            accum._bAnyReleased = true;
        if ( state._bTriggered == SW_TRUE )
            accum._bAnyTriggered = true;
        accum._maxHold = MathUtil::max( state._heldSeconds, accum._maxHold );
        // 뗀 순간 Completed/Canceled 판정은 바인딩마다 시간(`getEffectiveTriggerTime`)으로 본다. 맵 값과 비교하면 짧은 차지가 Canceled 로 나온다.
        if ( state._heldSeconds >= rules.getHoldTime( binding ) )
            accum._bAnyHoldReached = true;
        InputTriggerEvaluator::endFrame( state );

        if ( bRawDown )
        {
            float2& accumulator = BindingTypes::isRelative( binding ) ? accum._relativeValue : accum._totalValue;
            accumulator._x += bindingValue._x;
            accumulator._y += bindingValue._y;
        }
    }

    void InputMap::advanceActionPhase( ActionFrameState& frame, bool bPreviousDown, bool bAnyHoldReached )
    {
        const bool bNewlyDown = bPreviousDown == false && frame._bDown == SW_TRUE;
        if ( frame._bTriggered == SW_TRUE )
        {
            frame._currentPhase = ActionPhase::Triggered;
        }
        else if ( frame._bPressed == SW_TRUE || bNewlyDown )
        {
            frame._currentPhase = ActionPhase::Started;
        }
        else if ( frame._bDown == SW_TRUE )
        {
            frame._currentPhase = ActionPhase::Ongoing;
        }
        else if ( frame._bReleased == SW_TRUE )
        {
            frame._currentPhase = ( frame._currentPhase == ActionPhase::Triggered || frame._currentPhase == ActionPhase::Ongoing || bAnyHoldReached )
                                    ? ActionPhase::Completed
                                    : ActionPhase::Canceled;
        }
        else
        {
            frame._currentPhase = ActionPhase::None;
        }
    }

    float2 InputMap::composeActionValue( const float2& bounded, const float2& relative ) const
    {
        float2 value = bounded;
        if ( getAccessibilitySettings()._bInvertX )
            value._x = -value._x;
        if ( getAccessibilitySettings()._bInvertY )
            value._y = -value._y;
        if ( getAccessibilitySettings()._digitalNormalization == DigitalNormalization::Circular )
        {
            const float32 lengthSq = value._x * value._x + value._y * value._y;
            if ( lengthSq > 1.0f )
            {
                const float32 invLength = 1.0f / MathUtil::sqrt( lengthSq );
                value._x *= invLength;
                value._y *= invLength;
            }
        }
        else
        {
            value._x = MathUtil::clamp( value._x, -1.0f, 1.0f );
            value._y = MathUtil::clamp( value._y, -1.0f, 1.0f );
        }
        return float2{ value._x + relative._x, value._y + relative._y };
    }

    InputBindingState InputMap::makeBindingState( const ActionBinding& binding ) const
    {
        float2            unused{ 0.0f, 0.0f };
        InputBindingState state{};
        state._bPhysicalDown = evaluateBindingDown( binding, state, unused, SlotRead::Device ) ? SW_TRUE : SW_FALSE;
        return state;
    }

    bool InputMap::isKeyboardKeyDown( Key key, SlotRead read ) const
    {
        if ( _pInput == nullptr || usesKeyboardMouse() == false )
            return false;
        if ( read == SlotRead::Device )
            return _pInput->getKeyboard() != nullptr && _pInput->getKeyboard()->isKeyDown( key );
        if ( _bKeyboardFocusIgnored == SW_TRUE )
            return isToolKeyboardHidden() == false && _pInput->getKeyboard() != nullptr && _pInput->getKeyboard()->isKeyDown( key );
        return _pInput->isKeyDown( key );
    }

    bool InputMap::isToolKeyboardHidden() const
    {
        return _bReadsToolKeyboard == SW_FALSE && _pInput->getKeyboardFocus() == InputKeyboardFocus::Tool;
    }

    optional<InputKey> InputMap::findUserSlot( const InputKey& slot ) const
    {
        if ( _userDevices.has_value() == false )
            return slot;
        if ( slot._deviceType != InputDeviceType::Gamepad )
            return _userDevices->_bKeyboardMouse == SW_TRUE ? optional<InputKey>{ slot } : optional<InputKey>{};
        if ( _userDevices->_padIndex.has_value() == false )
            return nullopt;
        InputKey userSlot     = slot;
        userSlot._deviceIndex = static_cast<uint8>( *_userDevices->_padIndex );
        return userSlot;
    }

    const IInputDevice* InputMap::findSlotDevice( const InputKey& slot, SlotRead read ) const
    {
        const optional<InputKey> userSlot  = findUserSlot( slot );
        const IInputDevice*      pDevice   = _pInput != nullptr && userSlot.has_value() ? _pInput->getDevice( userSlot->_deviceType, userSlot->_deviceIndex ) : nullptr;
        const bool               bGameRead = pDevice != nullptr && read == SlotRead::Game;
        if ( bGameRead && isSlotHiddenByConsole( *userSlot ) )
            return nullptr;
        return pDevice;
    }

    bool InputMap::isSlotDown( const InputKey& slot, SlotRead read ) const
    {
        const IInputDevice* pDevice = findSlotDevice( slot, read );
        return pDevice != nullptr && pDevice->isControlDown( slot._controlIndex );
    }

    bool InputMap::wasSlotPressed( const InputKey& slot, SlotRead read ) const
    {
        const IInputDevice* pDevice = findSlotDevice( slot, read );
        return pDevice != nullptr && pDevice->wasControlPressed( slot._controlIndex );
    }

    bool InputMap::isSlotHeldThisFrame( const InputKey& slot, SlotRead read ) const
    {
        return isSlotDown( slot, read ) || wasSlotPressed( slot, read );
    }

    bool InputMap::isSlotHiddenByConsole( const InputKey& slot ) const
    {
        // 포커스를 무시하는 맵(셸 · UI · 에디터)도 도구 포커스 동안의 키는 도구 자신의 맵만 본다.
        if ( _bKeyboardFocusIgnored == SW_TRUE )
            return slot._deviceType == InputDeviceType::Keyboard && isToolKeyboardHidden();
        // 개발 콘솔이 입력을 쥔 동안 게임 맵은 키보드 바인딩과 패드 바인딩을 모두 "안 눌림" 으로 본다(패드는 디버그 키 맵이 콘솔 조작에 쓴다).
        if ( slot._deviceType == InputDeviceType::Keyboard )
            return _pInput->isKeyVisibleToGame( static_cast<Key>( slot._controlIndex ) ) == false;
        if ( slot._deviceType == InputDeviceType::Gamepad )
            return _pInput->isGamepadControlVisibleToGame( slot._deviceIndex, slot._controlIndex ) == false;
        return false;
    }

    bool InputMap::isBaseKeySuppressedByModifier( const ActionBinding& binding, SlotRead read ) const
    {
        if ( _bSuppressBaseActionOnChord == SW_FALSE || binding._arrSlot[0]._deviceType != InputDeviceType::Keyboard )
            return false;
        const Key key = static_cast<Key>( binding._arrSlot[0]._controlIndex );
        if ( ModifierKeyTable::findBit( key ) != ModifierKey::None )
            return false;
        ModifierKey heldMask = ModifierKey::None;
        for ( const ModifierKeyTable::Info& family : ModifierKeyTable::kArrInfo )
        {
            if ( isKeyboardKeyDown( family._left, read ) || isKeyboardKeyDown( family._right, read ) )
                heldMask = heldMask | family._bit;
        }
        if ( EnumUtil::hasAnyFlag( heldMask, ModifierKey::Ctrl | ModifierKey::Alt ) )
            return true;
        if ( heldMask == ModifierKey::None || binding._modifierMask != ModifierKey::None )
            return false; // 조합 바인딩 자신은 정확 일치(`isShortcutModifierSetExact`)가 맡는다
        // Shift · Super 는 혼자서는 맨 키를 막지 않는다(Shift 달리기 + WASD). 다만 같은 키에 지금 눌린 수정 키와 꼭 맞는 조합 바인딩이 있으면 그것이 이긴다 —
        // 맨 Z 와 Shift+Z 가 함께 발화해 서로 지웠다(배치 회전). 언리얼 Enhanced Input 의 코드 막기(Chord Blocker)와 같은 자리다.
        for ( const InputMapDef::ActionDef& action : _def.getActions() )
        {
            for ( const InputMapDef::BindingDef& otherDef : action._listBinding )
            {
                const ActionBinding& other    = otherDef._binding;
                const bool           bSameKey = other._arrSlot[0]._deviceType == InputDeviceType::Keyboard && other._arrSlot[0]._controlIndex == binding._arrSlot[0]._controlIndex;
                if ( bSameKey && other._modifierMask == heldMask )
                    return true;
            }
        }
        return false;
    }

    GamepadDevice* InputMap::findBindingPad( const ActionBinding& binding ) const
    {
        const bool           bUserPad = _userDevices.has_value();
        GamepadDevice* const pPad     = bUserPad == false                   ? _pInput->getGamepad( binding._deviceIndex )
                                      : _userDevices->_padIndex.has_value() ? _pInput->getGamepad( *_userDevices->_padIndex )
                                                                            : nullptr;
        return pPad != nullptr && pPad->isConnected() ? pPad : nullptr;
    }

    bool InputMap::evaluateGamepadGyro( const ActionBinding& binding, float2& outValue ) const
    {
        const AccessibilitySettings& settings = getAccessibilitySettings();
        if ( settings._gyroMode == GyroAimMode::Off )
            return false;
        const hashed_string& holdAction    = binding._holdAction;
        const bool           bHoldRequired = settings._gyroMode == GyroAimMode::WhileAiming && holdAction.empty() == false;
        if ( bHoldRequired )
        {
            const bool bHeld = settings.isToggleAction( holdAction ) ? isActionToggled( holdAction ) : isActionDown( holdAction );
            if ( bHeld == false )
                return false;
        }

        const GamepadDevice* pPad = findBindingPad( binding );
        float3               rate = pPad != nullptr ? pPad->getGyro() : float3{};
        // 기기 본체의 자이로(폰)는 패드 자이로가 없을 때만 읽는다 — 패드에 꽂은 폰이 같은 회전을 두 번 내지 않는다.
        // 로컬 멀티의 사용자 맵에는 주지 않는다(누구의 기기인지 없다)
        const bool bNoPadRate   = rate._x == 0.0f && rate._y == 0.0f && rate._z == 0.0f;
        const bool bHostBinding = _userDevices.has_value() == false && binding._deviceIndex == 0;
        if ( bNoPadRate && bHostBinding )
        {
            if ( const GamepadDevice* const pHostSlot = _pInput->getGamepad( 0 ) )
                rate = pHostSlot->getDeviceGyro();
        }

        // 마우스 이동과 같은 부호로 낸다(x 오른쪽 +, y 아래 +). 데드존은 두 성분의 크기에 건다.
        const float2  turnRate{ rate._y, -rate._x };
        const float32 speed = MathUtil::sqrt( turnRate._x * turnRate._x + turnRate._y * turnRate._y );
        if ( speed <= binding._deadzone )
            return false;

        const float32 scale = _lastDeltaSeconds * binding._scale * settings._gyroSensitivity;
        outValue            = float2{ turnRate._x * scale * ( settings._bInvertX ? -1.0f : 1.0f ), turnRate._y * scale * ( settings._bInvertY ? -1.0f : 1.0f ) };
        return true;
    }

    bool InputMap::evaluateGamepadStick( const ActionBinding& binding, float2& outValue ) const
    {
        const GamepadDevice* pPad = findBindingPad( binding );
        if ( pPad == nullptr )
            return false;
        const float2 stick = ( binding._stick == GamepadStick::Left ) ? pPad->getLeftStick() : pPad->getRightStick();
        // 한 성분만 내는 바인딩은 다른 성분을 읽지 않는다 — 원형 데드존이 두 성분을 함께 정규화하면 다른 성분이 1D 값에 섞인다.
        float32 stickX = binding._stickAxis == GamepadStickAxis::Y ? 0.0f : stick._x;
        float32 stickY = binding._stickAxis == GamepadStickAxis::X ? 0.0f : stick._y;

        const float32 bindingDeadzone = binding._stickDeadzone.value_or( _pInput->getTriggerRules().getSettings()._stickDeadzone );
        const float32 inDeadzone      = getAccessibilitySettings()._stickDeadzoneOverride >= 0.0f ? getAccessibilitySettings()._stickDeadzoneOverride : bindingDeadzone;
        const float32 outDeadzone     = binding._outerDeadzone > inDeadzone ? binding._outerDeadzone : 1.0f;

        if ( getAccessibilitySettings()._deadzoneShape == DeadzoneShape::Radial )
        {
            const float2 shaped = StickDeadzone::applyRadialDeadzone( float2{ stickX, stickY }, inDeadzone, outDeadzone, binding._responseExponent );
            stickX              = shaped._x;
            stickY              = shaped._y;
        }
        else // Axial
        {
            stickX = InputMapInternal::applyAxialDeadzone( stickX, inDeadzone, outDeadzone, binding._responseExponent );
            stickY = InputMapInternal::applyAxialDeadzone( stickY, inDeadzone, outDeadzone, binding._responseExponent );
        }

        stickX *= getAccessibilitySettings()._gamepadSensitivity._x;
        stickY *= getAccessibilitySettings()._gamepadSensitivity._y;
        if ( BindingTypes::isRelative( binding ) )
        {
            // 이동량으로 쓰는 스틱: 배율과 프레임 시간을 곱하고, 반전은 마우스 이동처럼 여기서 한 번만 적용한다(액션 값 단계는 이동량을 반전하지 않는다).
            // 한 성분만 내는 스틱(확대 같은 1D 액션)은 시점 반전을 받지 않는다 — 반전 설정은 2D 시점 이동의 것이다.
            const float32 frameScale = binding._bScaleByDelta ? _lastDeltaSeconds : 1.0f;
            const bool    bLook      = binding._stickAxis == GamepadStickAxis::Both;
            stickX *= binding._axisScale._x * frameScale * ( bLook && getAccessibilitySettings()._bInvertX ? -1.0f : 1.0f );
            stickY *= binding._axisScale._y * frameScale * ( bLook && getAccessibilitySettings()._bInvertY ? -1.0f : 1.0f );
        }
        // 한 성분만 내는 바인딩은 그 성분이 1D 값(x)이다 — getAxis1D 가 x 를 읽는다.
        if ( binding._stickAxis == GamepadStickAxis::X )
        {
            stickY = 0.0f;
        }
        else if ( binding._stickAxis == GamepadStickAxis::Y )
        {
            stickX = stickY;
            stickY = 0.0f;
        }
        outValue = float2{ stickX, stickY };
        return ( stickX != 0.0f || stickY != 0.0f );
    }

    bool InputMap::evaluateVirtualJoystick( const ActionBinding& binding, InputBindingState& inoutState, float2& outValue, SlotRead read ) const
    {
        const bool bActivationDown = isSlotDown( binding._arrSlot[0], read );

        if ( bActivationDown == false )
        {
            inoutState._bJoystickAnchored = SW_FALSE;
            return false;
        }

        const int2   currentTilePosition = _pInput->getMousePosition();
        const float2 currentPosition     = currentTilePosition.toFloat2();

        // 앵커는 고정 좌표가 아니라 활성화 버튼을 처음 누른 지점에 놓는다(모바일 온스크린 스틱에서 흔한 방식).
        if ( inoutState._bJoystickAnchored == SW_FALSE )
        {
            inoutState._joystickAnchor    = currentPosition;
            inoutState._bJoystickAnchored = SW_TRUE;
        }

        outValue = VirtualJoystick::computeVector( inoutState._joystickAnchor, currentPosition, binding._scale, binding._deadzone, binding._outerDeadzone );
        return ( outValue._x != 0.0f || outValue._y != 0.0f );
    }

    bool InputMap::isShortcutModifierSetExact( const ActionBinding& binding, SlotRead read ) const
    {
        // 요구한 키만 보면 Ctrl+Shift+Z 가 Ctrl+Z 도 함께 발화시킨다. 눌린 수정 키 집합이 마스크와 같아야 한다.
        // 방아쇠 키 자신이 수정 키(Ctrl+LeftShift)면 그 키는 늘 눌려 있으므로 비교에서 뺀다.
        const bool bKeyboardTrigger = binding._arrSlot[0]._deviceType == InputDeviceType::Keyboard;
        const Key  triggerKey       = static_cast<Key>( binding._arrSlot[0]._controlIndex );
        for ( const ModifierKeyTable::Info& family : ModifierKeyTable::kArrInfo )
        {
            const bool bTriggerInFamily = triggerKey == family._left || triggerKey == family._right;
            if ( bKeyboardTrigger && bTriggerInFamily )
                continue;
            const bool bRequired = EnumUtil::hasAnyFlag( binding._modifierMask, family._bit );
            const bool bHeld     = isKeyboardKeyDown( family._left, read ) || isKeyboardKeyDown( family._right, read );
            if ( bRequired != bHeld )
                return false;
        }
        return true;
    }

    // 긴 케이스(스틱 · 가상 조이스틱 · 단축키 수정 키)는 함수로 뺐고, 남은 것은 종류마다 짧은 switch 디스패처라 나누지 않는다.
    bool InputMap::evaluateBindingDown( const ActionBinding& binding, InputBindingState& inoutState, float2& outValue, SlotRead read ) const
    {
        if ( _pInput == nullptr )
            return false;
        // 이동량과 "아무 키" 신호는 눌려 있는 상태가 없어 이어 갈 장치 눌림이 없다. 있는 척하면 다음 신호가 새 누름이 아닌 것으로 읽힌다.
        const bool bHasNoDownState = BindingTypes::isRelative( binding._type ) || binding._type == BindingType::AnyKey;
        if ( read == SlotRead::Device && bHasNoDownState )
            return false;

        switch ( binding._type )
        {
            case BindingType::SingleSlot:
            {
                if ( isSlotHeldThisFrame( binding._arrSlot[0], read ) && isBaseKeySuppressedByModifier( binding, read ) == false )
                {
                    outValue = float2{ 1.0f, 0.0f };
                    return true;
                }
                return false;
            }
            case BindingType::Axis1DComposite:
            {
                float32 axisValue = 0.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[0], read ) )
                    axisValue -= 1.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[1], read ) )
                    axisValue += 1.0f;
                outValue = float2{ axisValue, 0.0f };
                return axisValue != 0.0f;
            }
            case BindingType::Vector2DComposite:
            {
                float2 kbdVector{ 0.0f, 0.0f };
                if ( isSlotHeldThisFrame( binding._arrSlot[0], read ) )
                    kbdVector._y += 1.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[1], read ) )
                    kbdVector._y -= 1.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[2], read ) )
                    kbdVector._x -= 1.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[3], read ) )
                    kbdVector._x += 1.0f;

                const float32 lengthSq = kbdVector._x * kbdVector._x + kbdVector._y * kbdVector._y;
                if ( getAccessibilitySettings()._digitalNormalization == DigitalNormalization::Circular && lengthSq > 1.0f )
                {
                    const float32 invLength = 1.0f / MathUtil::sqrt( lengthSq );
                    kbdVector._x *= invLength;
                    kbdVector._y *= invLength;
                }
                outValue = kbdVector;
                return ( kbdVector._x != 0.0f || kbdVector._y != 0.0f );
            }
            case BindingType::GamepadStick2D:
            {
                return evaluateGamepadStick( binding, outValue );
            }
            case BindingType::Chord:
            {
                if ( isSlotHeldThisFrame( binding._arrSlot[0], read ) && isSlotHeldThisFrame( binding._arrSlot[1], read ) ) // 한 프레임 안에 눌렀다 뗀 것도 누름이다(단일 슬롯과 같다)
                {
                    outValue = float2{ 1.0f, 0.0f };
                    return true;
                }
                return false;
            }
            case BindingType::MouseDelta2D:
            {
                const float2 movement = _pInput->getMouse() != nullptr && usesKeyboardMouse() ? _pInput->getMouse()->getMovementDelta() : float2{};
                outValue._x           = movement._x * binding._scale * getAccessibilitySettings()._mouseSensitivity._x * ( getAccessibilitySettings()._bInvertX ? -1.0f : 1.0f );
                outValue._y           = movement._y * binding._scale * getAccessibilitySettings()._mouseSensitivity._y * ( getAccessibilitySettings()._bInvertY ? -1.0f : 1.0f );
                return ( movement._x != 0.0f || movement._y != 0.0f );
            }
            case BindingType::MouseWheel1D:
            {
                const float32 wheel = usesKeyboardMouse() ? _pInput->getMouseWheel() : 0.0f;
                outValue            = float2{ wheel * binding._scale, 0.0f };
                return wheel != 0.0f;
            }
            case BindingType::VirtualJoystick2D:
            {
                return evaluateVirtualJoystick( binding, inoutState, outValue, read );
            }
            case BindingType::GamepadGyro2D:
            {
                return evaluateGamepadGyro( binding, outValue );
            }
            case BindingType::Shortcut:
            {
                // 포커스를 무시하는 맵에서 게임 눈과 장치 눈의 차이는 도구 포커스 가림뿐이다. Ctrl · Alt 조합은 글자가 아니라 그 가림을 걷는다(`setToolShortcutReader`).
                const bool     bNonTextChord = EnumUtil::hasAnyFlag( binding._modifierMask, ModifierKey::Ctrl | ModifierKey::Alt );
                const SlotRead chordRead     = read == SlotRead::Game && _bReadsToolShortcut == SW_TRUE && _bKeyboardFocusIgnored == SW_TRUE && bNonTextChord ? SlotRead::Device : read;
                if ( isShortcutModifierSetExact( binding, chordRead ) == false )
                    return false;

                if ( isSlotHeldThisFrame( binding._arrSlot[0], chordRead ) )
                {
                    outValue = float2{ 1.0f, 0.0f };
                    return true;
                }
                return false;
            }
            case BindingType::AnyKey:
            {
                const bool bAny = _pInput->wasAnyInputPressed();
                if ( bAny )
                    outValue = float2{ 1.0f, 0.0f };
                return bAny;
            }
            case BindingType::Count:
            {
                // `Count` 는 바인딩이 가질 수 없는 값이다. 매 프레임 도는 경로라 로그는 남기지 않고 개발 빌드에서 단언으로 멈춘다.
                SW_ASSERT( false );
                return false;
            }
        }
    }

    InputMap::ActionBuffer::ActionBuffer()
        : _listBufferedAction{}
        , _listCommandHistory{}
        , _elapsedSeconds{ 0.0f }
    {
    }

    void InputMap::ActionBuffer::clear()
    {
        _elapsedSeconds = 0.0f;
        _listBufferedAction.clear();
        _listCommandHistory.clear();
    }

    void InputMap::ActionBuffer::update( float32 deltaSeconds )
    {
        _elapsedSeconds += deltaSeconds;
        for ( BufferedActionItem& item : _listBufferedAction )
        {
            (void)item._expiry.update( RealSeconds{ deltaSeconds } ); // 지우기는 앞에서부터라 끝남은 아래 isActive 로 본다
        }
        while ( _listBufferedAction.empty() == false && _listBufferedAction.front()._expiry.isActive() == false )
        {
            _listBufferedAction.popFront();
        }
        while ( _listCommandHistory.empty() == false && ( _elapsedSeconds - _listCommandHistory.front()._timestamp ) > kHistoryDuration.toSecondsFloat32() )
        {
            _listCommandHistory.popFront();
        }
    }

    void InputMap::ActionBuffer::recordTriggered( const hashed_string& action )
    {
        CommandHistoryEntry entry;
        entry._action    = action;
        entry._timestamp = _elapsedSeconds;
        _listCommandHistory.push( entry );
    }

    bool InputMap::ActionBuffer::wasCommandSequenceTriggered( const vector<hashed_string>& listSequence, Duration maxWindow ) const
    {
        if ( listSequence.empty() || _listCommandHistory.size() < listSequence.size() )
            return false;

        const float32 maxWindowSeconds = maxWindow.toSecondsFloat32(); // 이력 시각은 누적기와 같은 float

        // 최근 이력부터 거꾸로 맞춘다. 창은 마지막 커맨드가 맞은 시각에서 잰다.
        size_t  remaining = listSequence.size();
        float32 lastTime  = 0.0f;
        for ( int32 index = static_cast<int32>( _listCommandHistory.size() ) - 1; index >= 0; --index )
        {
            const CommandHistoryEntry& historyEntry = _listCommandHistory[static_cast<uint32>( index )];
            const bool                 bStarted     = remaining < listSequence.size();
            if ( bStarted && ( lastTime - historyEntry._timestamp ) > maxWindowSeconds )
                return false;
            if ( historyEntry._action != listSequence[remaining - 1] )
                continue;
            if ( bStarted == false )
                lastTime = historyEntry._timestamp;
            if ( --remaining == 0 )
                return true;
        }
        return false;
    }

    bool InputMap::ActionBuffer::wasCommandPatternTriggered( const hashed_string& pattern, Duration maxWindow ) const
    {
        string_view patternText = pattern.view();
        if ( patternText.empty() || _listCommandHistory.empty() )
            return false;

        vector<hashed_string> listExpected;
        string                actionToken;

        for ( const utf8 character : patternText )
        {
            if ( character == '2' )
                listExpected.push_back( "Down" );
            else if ( character == '3' )
                listExpected.push_back( "DownRight" );
            else if ( character == '6' )
                listExpected.push_back( "Right" );
            else if ( character == '4' )
                listExpected.push_back( "Left" );
            else if ( character == '1' )
                listExpected.push_back( "DownLeft" );
            else if ( character == '7' )
                listExpected.push_back( "UpLeft" );
            else if ( character == '8' )
                listExpected.push_back( "Up" );
            else if ( character == '9' )
                listExpected.push_back( "UpRight" );
            else
                actionToken.push_back( character );
        }

        if ( actionToken.empty() == false )
            listExpected.push_back( hashed_string( actionToken ) );

        if ( listExpected.empty() )
            return false;

        return wasCommandSequenceTriggered( listExpected, maxWindow );
    }

    // InputMap::AccessibilitySettings — 플레이어마다의 입력 설정(토글 액션 목록).

    InputMap::AccessibilitySettings::AccessibilitySettings()
        : _mouseSensitivity{ 1.0f, 1.0f }
        , _gamepadSensitivity{ 1.0f, 1.0f }
        , _stickDeadzoneOverride{ -1.0f }
        , _gyroSensitivity{ 1.0f }
        , _deadzoneShape{ DeadzoneShape::Radial }
        , _digitalNormalization{ DigitalNormalization::Circular }
        , _gyroMode{ GyroAimMode::WhileAiming }
        , _bInvertX{ SW_FALSE }
        , _bInvertY{ SW_FALSE }
        , _listToggleAction{}
    {
    }

    void InputMap::AccessibilitySettings::setToggleAction( const hashed_string& action, bool bToggle )
    {
        if ( action.empty() )
            return;
        if ( bToggle == false )
        {
            (void)VectorUtil::removeSingle( _listToggleAction, action ); // 없으면 지울 것이 없다
            return;
        }
        VectorUtil::addUnique( _listToggleAction, action );
    }

    bool InputMap::AccessibilitySettings::isToggleAction( const hashed_string& action ) const
    {
        return VectorUtil::contains( _listToggleAction, action );
    }
} // namespace sw
