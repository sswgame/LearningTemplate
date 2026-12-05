/**
 * @file UIAAccessibilityBridge.cpp
 * @brief Windows UI Automation 으로 런타임 UI 를 내레이터 같은 스크린 리더에 잇는 브리지입니다.
 * @details 창의 `WM_GETOBJECT`(접근성 클라이언트의 요청)에 UIA 제공자 트리로 답한다. 제공자는 위젯을 쥐지 않고 (화면 핸들, 위젯 번호)로 찾아 값을 그때그때 읽는다 —
 *          위젯이 사라진 제공자는 "요소 없음"(`UIA_E_ELEMENTNOTAVAILABLE`)으로 답한다. 접근성 클라이언트가 안 붙어 있으면 아무 일도 하지 않는다(`UiaClientsAreListening`).
 *          UIA 가 메인 스레드로 옮겨 부르도록(`ProviderOptions_UseComThreading`) 해 두어 UI 상태를 읽고 쓰는 호출은 모두 메인(게임) 스레드에서 일어난다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Accessibility/AccessibleInfo.h"
#include "Engine/UI/Accessibility/IUIAccessibilityBridge.h"
#include "Engine/UI/Accessibility/UIAccessibilityActions.h"
#include "Engine/UI/Accessibility/UIAccessibilitySnapshot.h"
#include "Engine/UI/Accessibility/UIAccessibilitySubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/Window/GenericWindow.h"

#include <objbase.h> // WIN32_LEAN_AND_MEAN 이면 `interface` 매크로가 없다 — UIAutomation.h 가 쓴다
#include <UIAutomation.h>
#include <oleauto.h>
#include <utility>

namespace sw
{
    /**
     * @struct UIAAccessibility
     * @brief Windows UI Automation 연결의 순수 부분과 브리지 만들기입니다.
     */
    struct UIAAccessibility
    {
        /** @brief 역할에 해당하는 UIA 컨트롤 타입 번호입니다(`UIA_ButtonControlTypeId` 등. 역할 `None` 은 0). */
        [[nodiscard]] static int32 getControlType( AccessibleRole role );
        /**
         * @brief @p window 의 `WM_GETOBJECT` 에 답하는 브리지를 만들어 창에 훅을 겁니다. 브리지를 지우면(또는 UI 시스템에서 빼면) 훅이 풀린다.
         * @details 창과 UI 시스템은 브리지보다 오래 살아야 한다(호스트가 UI 시스템에서 브리지를 먼저 뺀다).
         */
        [[nodiscard]] static unique_ptr<IUIAccessibilityBridge> createBridge( UISubsystem& ui, GenericWindow& window );
    };

    namespace
    {
        struct UIAAccessibilityBridgeInternal
        {
            /** @brief 한 번에 바꾸는 크기가 정해지지 않은 범위의 큰 단계(범위의 10%)입니다. */
            static constexpr float64 kLargeChangeFraction = 0.1;

            /** @brief UIA 요소가 사라졌음을 알리는 오류 값입니다(위젯이 지워졌거나 브리지가 내려갔다). */
            static HRESULT makeElementNotAvailable() { return static_cast<HRESULT>( UIA_E_ELEMENTNOTAVAILABLE ); }
            static HRESULT makeNotSupported() { return static_cast<HRESULT>( UIA_E_NOTSUPPORTED ); }

            /** @brief UTF-8 글을 BSTR 로 바꿉니다(호출한 쪽이 `SysFreeString`). 빈 글은 빈 BSTR 입니다. */
            static BSTR makeBstr( string_view text )
            {
                if ( text.empty() )
                    return SysAllocString( L"" );
                const int32 wideCount = MultiByteToWideChar( CP_UTF8, 0, text.data(), static_cast<int32>( text.size() ), nullptr, 0 );
                if ( wideCount <= 0 )
                    return SysAllocString( L"" );
                BSTR result = SysAllocStringLen( nullptr, static_cast<UINT>( wideCount ) );
                if ( result != nullptr )
                    (void)MultiByteToWideChar( CP_UTF8, 0, text.data(), static_cast<int32>( text.size() ), result, wideCount );
                return result;
            }

            static void setInt( VARIANT& outValue, int32 value )
            {
                outValue.vt   = VT_I4;
                outValue.lVal = value;
            }
            static void setBool( VARIANT& outValue, bool bValue )
            {
                outValue.vt      = VT_BOOL;
                outValue.boolVal = bValue ? VARIANT_TRUE : VARIANT_FALSE;
            }
            static void setBstr( VARIANT& outValue, string_view text )
            {
                outValue.vt      = VT_BSTR;
                outValue.bstrVal = makeBstr( text );
            }

            /**
             * @brief 브리지와 제공자가 함께 쥐는 상태입니다. 제공자는 클라이언트가 브리지보다 오래 쥘 수 있어 브리지를 직접 가리키지 않고 이것을 가리킨다.
             * @details 브리지가 내려가면 `_pUI` 를 비워 제공자가 "요소 없음"으로 답하게 한다. 접근성 트리 스냅샷은 UI 가 갱신될 때마다 낡은 것으로 표시된다.
             */
            struct Core
            {
                UISubsystem*            _pUI{ nullptr };
                GenericWindow*          _pWindow{ nullptr };
                UIAccessibilitySnapshot _snapshot{};
                bool                    _bSnapshotValid{ SW_FALSE };
                LONG                    _refCount{ 1 };

                void addRef() { InterlockedIncrement( &_refCount ); }
                void release()
                {
                    if ( InterlockedDecrement( &_refCount ) == 0 )
                        sw_delete( this );
                }
                HWND getHwnd() const { return _pWindow != nullptr ? static_cast<HWND>( _pWindow->tryGetWin32Handle() ) : nullptr; }
                /** @brief 지금 접근성 트리입니다(UI 가 갱신된 뒤 처음 물으면 새로 뽑는다). UI 시스템이 내려갔으면 nullptr 입니다. */
                const UIAccessibilitySnapshot* findSnapshot()
                {
                    if ( _pUI == nullptr )
                        return nullptr;
                    if ( _bSnapshotValid == false )
                    {
                        UIAccessibilitySubsystem::populateSnapshot( *_pUI, _snapshot );
                        _bSnapshotValid = SW_TRUE;
                    }
                    return &_snapshot;
                }
            };

            /** @brief 노드 @p parent 의 자식 중 첫째(@p bFirst)나 마지막입니다. 없으면 비어 있다. 루트 아래는 @p parent 가 비어 있습니다. */
            static optional<uint32> findChild( const UIAccessibilitySnapshot& snapshot, const optional<uint32>& parent, bool bFirst )
            {
                optional<uint32> found;
                for ( size_t index = 0; index < snapshot._listNode.size(); ++index )
                {
                    if ( snapshot._listNode[index]._parent != parent )
                        continue;
                    found = static_cast<uint32>( index );
                    if ( bFirst )
                        break;
                }
                return found;
            }

            /** @brief 같은 부모의 이웃 노드입니다(@p bForward 면 다음, 아니면 앞). 없으면 비어 있다. */
            static optional<uint32> findSibling( const UIAccessibilitySnapshot& snapshot, uint32 node, bool bForward )
            {
                const optional<uint32>& parent = snapshot._listNode[node]._parent;
                if ( bForward )
                {
                    for ( size_t index = size_t{ node } + 1; index < snapshot._listNode.size(); ++index )
                    {
                        if ( snapshot._listNode[index]._parent == parent )
                            return static_cast<uint32>( index );
                    }
                    return nullopt;
                }
                for ( uint32 index = node; index > 0; --index )
                {
                    if ( snapshot._listNode[index - 1u]._parent == parent )
                        return index - 1u;
                }
                return nullopt;
            }

            class Element;

            /** @brief 요소를 만들어 AddRef 된 채 돌려줍니다. */
            static Element* createElement( Core& core, uint32 screen, WidgetID widget, bool bRoot );

            /**
             * @class Element
             * @brief UIA 제공자 하나입니다(루트 하나와 위젯마다). 필요한 인터페이스를 한 객체가 다 구현하고 `GetPatternProvider` 가 역할에 맞는 것만 내준다.
             */
            class Element final : public IRawElementProviderSimple,
                                  public IRawElementProviderFragment,
                                  public IRawElementProviderFragmentRoot,
                                  public IInvokeProvider,
                                  public IToggleProvider,
                                  public IValueProvider,
                                  public IRangeValueProvider
            {
            public:
                Element( Core& core, uint32 screen, WidgetID widget, bool bRoot )
                    : _pCore{ &core }
                    , _screen{ screen }
                    , _widget{ std::move( widget ) }
                    , _refCount{ 1 }
                    , _bRoot{ bRoot }
                {
                    _pCore->addRef();
                }

                ~Element() { _pCore->release(); }

                Element( const Element& )            = delete;
                Element& operator=( const Element& ) = delete;

                // --- IUnknown ----------------------------------------------------------------
                ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>( InterlockedIncrement( &_refCount ) ); }
                ULONG STDMETHODCALLTYPE Release() override
                {
                    const LONG count = InterlockedDecrement( &_refCount );
                    if ( count == 0 )
                        sw_delete( this );
                    return static_cast<ULONG>( count );
                }
                HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void** ppOutObject ) override
                {
                    if ( ppOutObject == nullptr )
                        return E_INVALIDARG;
                    *ppOutObject = nullptr;
                    if ( riid == __uuidof( IUnknown ) || riid == __uuidof( IRawElementProviderSimple ) )
                        *ppOutObject = static_cast<IRawElementProviderSimple*>( this );
                    else if ( riid == __uuidof( IRawElementProviderFragment ) )
                        *ppOutObject = static_cast<IRawElementProviderFragment*>( this );
                    else if ( riid == __uuidof( IRawElementProviderFragmentRoot ) && _bRoot )
                        *ppOutObject = static_cast<IRawElementProviderFragmentRoot*>( this );
                    else if ( riid == __uuidof( IInvokeProvider ) )
                        *ppOutObject = static_cast<IInvokeProvider*>( this );
                    else if ( riid == __uuidof( IToggleProvider ) )
                        *ppOutObject = static_cast<IToggleProvider*>( this );
                    else if ( riid == __uuidof( IValueProvider ) )
                        *ppOutObject = static_cast<IValueProvider*>( this );
                    else if ( riid == __uuidof( IRangeValueProvider ) )
                        *ppOutObject = static_cast<IRangeValueProvider*>( this );
                    else
                        return E_NOINTERFACE;
                    AddRef();
                    return S_OK;
                }

                // --- IRawElementProviderSimple -------------------------------------------------
                HRESULT STDMETHODCALLTYPE get_ProviderOptions( ProviderOptions* pRetValue ) override
                {
                    // 메인 스레드로 옮겨 불린다(UI 상태는 게임 스레드만 만진다).
                    *pRetValue = static_cast<ProviderOptions>( ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading );
                    return S_OK;
                }

                HRESULT STDMETHODCALLTYPE GetPatternProvider( PATTERNID patternID, IUnknown** ppOutProvider ) override
                {
                    *ppOutProvider = nullptr;
                    if ( _bRoot )
                        return S_OK;
                    AccessibleInfo info{};
                    if ( copyInfo( info ) == false )
                        return makeElementNotAvailable();
                    bool bSupported = false;
                    switch ( patternID )
                    {
                        case UIA_InvokePatternId:
                        {
                            bSupported = info._role == AccessibleRole::Button;
                            break;
                        }
                        case UIA_TogglePatternId:
                        {
                            bSupported = info._role == AccessibleRole::CheckBox;
                            break;
                        }
                        case UIA_ValuePatternId:
                        {
                            bSupported = info._role == AccessibleRole::TextInput || info._role == AccessibleRole::ComboBox || info._role == AccessibleRole::SpinButton;
                            break;
                        }
                        case UIA_RangeValuePatternId:
                        {
                            bSupported = info._bHasRange;
                            break;
                        }
                        default:
                        {
                            break;
                        }
                    }
                    if ( bSupported == false )
                        return S_OK;
                    *ppOutProvider = static_cast<IRawElementProviderSimple*>( this ); // QueryInterface 가 요청한 패턴 인터페이스로 바꿔 준다
                    AddRef();
                    return S_OK;
                }

                HRESULT STDMETHODCALLTYPE GetPropertyValue( PROPERTYID propertyID, VARIANT* pRetValue ) override
                {
                    VariantInit( pRetValue );
                    if ( _bRoot )
                    {
                        // 창 자체의 속성(이름, 클래스, 창 핸들)은 호스트 제공자가 답한다. 프레임워크 이름만 우리가 말한다.
                        if ( propertyID == UIA_FrameworkIdPropertyId )
                            setBstr( *pRetValue, "SW" );
                        return S_OK;
                    }
                    AccessibleInfo info{};
                    if ( copyInfo( info ) == false )
                        return makeElementNotAvailable();
                    switch ( propertyID )
                    {
                        case UIA_ControlTypePropertyId:
                        {
                            setInt( *pRetValue, UIAAccessibility::getControlType( info._role ) );
                            break;
                        }
                        case UIA_NamePropertyId:
                        {
                            setBstr( *pRetValue, info._name );
                            break;
                        }
                        case UIA_IsEnabledPropertyId:
                        {
                            setBool( *pRetValue, ( info._states & AccessibleState::kDisabled ) == 0 );
                            break;
                        }
                        case UIA_HasKeyboardFocusPropertyId:
                        {
                            setBool( *pRetValue, ( info._states & AccessibleState::kFocused ) != 0 );
                            break;
                        }
                        case UIA_IsKeyboardFocusablePropertyId:
                        {
                            setBool( *pRetValue, ( info._states & AccessibleState::kFocusable ) != 0 );
                            break;
                        }
                        case UIA_IsControlElementPropertyId:
                        case UIA_IsContentElementPropertyId:
                        {
                            setBool( *pRetValue, true );
                            break;
                        }
                        case UIA_FrameworkIdPropertyId:
                        {
                            setBstr( *pRetValue, "SW" );
                            break;
                        }
                        case UIA_ProviderDescriptionPropertyId:
                        {
                            setBstr( *pRetValue, "SW Engine runtime UI" );
                            break;
                        }
                        default:
                        {
                            break; // 모르는 속성은 비워 둔다(UIA 가 기본값을 쓴다)
                        }
                    }
                    return S_OK;
                }

                HRESULT STDMETHODCALLTYPE get_HostRawElementProvider( IRawElementProviderSimple** ppOutHost ) override
                {
                    *ppOutHost = nullptr;
                    if ( _bRoot == false )
                        return S_OK;
                    const HWND hwnd = _pCore->getHwnd();
                    return hwnd != nullptr ? UiaHostProviderFromHwnd( hwnd, ppOutHost ) : S_OK;
                }

                // --- IRawElementProviderFragment --------------------------------------------------
                HRESULT STDMETHODCALLTYPE Navigate( NavigateDirection direction, IRawElementProviderFragment** ppOutFragment ) override
                {
                    *ppOutFragment                           = nullptr;
                    const UIAccessibilitySnapshot* pSnapshot = _pCore->findSnapshot();
                    if ( pSnapshot == nullptr )
                        return makeElementNotAvailable();
                    optional<uint32> target;
                    if ( _bRoot )
                    {
                        if ( direction == NavigateDirection_FirstChild )
                            target = findChild( *pSnapshot, nullopt, true );
                        else if ( direction == NavigateDirection_LastChild )
                            target = findChild( *pSnapshot, nullopt, false );
                        else
                            return S_OK; // 루트의 부모와 이웃은 호스트(창)가 답한다
                    }
                    else
                    {
                        const optional<uint32> found = pSnapshot->findNode( _screen, _widget );
                        if ( found.has_value() == false )
                            return makeElementNotAvailable();
                        const uint32 self = *found;
                        switch ( direction )
                        {
                            case NavigateDirection_Parent:
                            {
                                const optional<uint32>& parent = pSnapshot->_listNode[self]._parent;
                                if ( parent.has_value() == false )
                                {
                                    *ppOutFragment = createElement( *_pCore, 0, kInvalidWidgetID, true );
                                    return S_OK;
                                }
                                target = parent;
                                break;
                            }
                            case NavigateDirection_NextSibling:
                            {
                                target = findSibling( *pSnapshot, self, true );
                                break;
                            }
                            case NavigateDirection_PreviousSibling:
                            {
                                target = findSibling( *pSnapshot, self, false );
                                break;
                            }
                            case NavigateDirection_FirstChild:
                            {
                                target = findChild( *pSnapshot, self, true );
                                break;
                            }
                            case NavigateDirection_LastChild:
                            {
                                target = findChild( *pSnapshot, self, false );
                                break;
                            }
                        }
                    }
                    if ( target.has_value() == false )
                        return S_OK;
                    const AccessibleNode& node = pSnapshot->_listNode[*target];
                    *ppOutFragment             = createElement( *_pCore, node._screen, node._widget, false );
                    return S_OK;
                }

                HRESULT STDMETHODCALLTYPE GetRuntimeId( SAFEARRAY** ppOutRuntimeID ) override
                {
                    *ppOutRuntimeID = nullptr;
                    if ( _bRoot )
                        return S_OK; // 루트의 번호는 호스트(창)가 갖는다
                    // 위젯 토큰의 키(64 비트 — 요소가 토큰을 들고 있어 살아 있는 동안 유일하다)를 아래 · 위 32 비트 두 칸으로 싣는다.
                    const uint64 widgetKey = _widget.getKey();
                    const int32  arrID[4]  = { UiaAppendRuntimeId, static_cast<int32>( _screen ), static_cast<int32>( static_cast<uint32>( widgetKey ) ),
                                               static_cast<int32>( static_cast<uint32>( widgetKey >> 32 ) ) };
                    SAFEARRAY*   pArray    = SafeArrayCreateVector( VT_I4, 0, 4 );
                    if ( pArray == nullptr )
                        return E_OUTOFMEMORY;
                    for ( LONG index = 0; index < 4; ++index )
                    {
                        (void)SafeArrayPutElement( pArray, &index, const_cast<int32*>( &arrID[index] ) );
                    }
                    *ppOutRuntimeID = pArray;
                    return S_OK;
                }

                HRESULT STDMETHODCALLTYPE get_BoundingRectangle( UiaRect* pRetValue ) override
                {
                    *pRetValue      = UiaRect{};
                    const HWND hwnd = _pCore->getHwnd();
                    if ( _bRoot )
                    {
                        RECT client{};
                        if ( hwnd == nullptr || GetClientRect( hwnd, &client ) == FALSE )
                            return S_OK;
                        POINT origin{ 0, 0 };
                        (void)ClientToScreen( hwnd, &origin );
                        *pRetValue = UiaRect{ static_cast<float64>( origin.x ), static_cast<float64>( origin.y ), static_cast<float64>( client.right ), static_cast<float64>( client.bottom ) };
                        return S_OK;
                    }
                    const UIAccessibilitySnapshot* pSnapshot = _pCore->findSnapshot();
                    const optional<uint32>         node      = pSnapshot != nullptr ? pSnapshot->findNode( _screen, _widget ) : nullopt;
                    if ( node.has_value() == false || hwnd == nullptr )
                        return makeElementNotAvailable();
                    const float4 client = _pCore->_pUI->getViewport().toClientRect( pSnapshot->_listNode[*node]._bounds );
                    POINT        topLeft{ static_cast<LONG>( client._x ), static_cast<LONG>( client._y ) };
                    (void)ClientToScreen( hwnd, &topLeft );
                    *pRetValue = UiaRect{ static_cast<float64>( topLeft.x ), static_cast<float64>( topLeft.y ), static_cast<float64>( client._z ), static_cast<float64>( client._w ) };
                    return S_OK;
                }

                HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots( SAFEARRAY** ppOutRoot ) override
                {
                    *ppOutRoot = nullptr;
                    return S_OK;
                }

                HRESULT STDMETHODCALLTYPE SetFocus() override
                {
                    if ( _bRoot || _pCore->_pUI == nullptr )
                        return S_OK;
                    return UIAccessibilityActions::focus( *_pCore->_pUI, _screen, _widget ) ? S_OK : makeElementNotAvailable();
                }

                HRESULT STDMETHODCALLTYPE get_FragmentRoot( IRawElementProviderFragmentRoot** ppOutRoot ) override
                {
                    *ppOutRoot = createElement( *_pCore, 0, kInvalidWidgetID, true );
                    return S_OK;
                }

                // --- IRawElementProviderFragmentRoot ----------------------------------------------
                HRESULT STDMETHODCALLTYPE ElementProviderFromPoint( float64 x, float64 y, IRawElementProviderFragment** ppOutFragment ) override
                {
                    *ppOutFragment                           = nullptr;
                    const UIAccessibilitySnapshot* pSnapshot = _pCore->findSnapshot();
                    const HWND                     hwnd      = _pCore->getHwnd();
                    if ( pSnapshot == nullptr || hwnd == nullptr )
                        return S_OK;
                    POINT clientPoint{ static_cast<LONG>( x ), static_cast<LONG>( y ) };
                    (void)ScreenToClient( hwnd, &clientPoint );
                    const UIViewport&      viewport = _pCore->_pUI->getViewport();
                    const float64          scale    = viewport._uiScale > 0.0f ? static_cast<float64>( viewport._uiScale ) : 1.0;
                    const float64          uiX      = static_cast<float64>( clientPoint.x - viewport._pointerOrigin._x ) / scale;
                    const float64          uiY      = static_cast<float64>( clientPoint.y - viewport._pointerOrigin._y ) / scale;
                    const optional<uint32> found    = pSnapshot->findNodeAt( float2{ static_cast<float32>( uiX ), static_cast<float32>( uiY ) } );
                    if ( found.has_value() )
                        *ppOutFragment = createElement( *_pCore, pSnapshot->_listNode[*found]._screen, pSnapshot->_listNode[*found]._widget, false );
                    return S_OK;
                }

                HRESULT STDMETHODCALLTYPE GetFocus( IRawElementProviderFragment** ppOutFragment ) override
                {
                    *ppOutFragment                           = nullptr;
                    const UIAccessibilitySnapshot* pSnapshot = _pCore->findSnapshot();
                    if ( pSnapshot == nullptr || pSnapshot->_focusedNode.has_value() == false )
                        return S_OK;
                    const AccessibleNode& node = pSnapshot->_listNode[*pSnapshot->_focusedNode];
                    *ppOutFragment             = createElement( *_pCore, node._screen, node._widget, false );
                    return S_OK;
                }

                // --- IInvokeProvider · IToggleProvider ------------------------------------------------
                HRESULT STDMETHODCALLTYPE Invoke() override { return runAction(); }
                HRESULT STDMETHODCALLTYPE Toggle() override { return runAction(); }
                HRESULT STDMETHODCALLTYPE get_ToggleState( ToggleState* pRetValue ) override
                {
                    AccessibleInfo info{};
                    if ( copyInfo( info ) == false )
                        return makeElementNotAvailable();
                    *pRetValue = ( info._states & AccessibleState::kChecked ) != 0 ? ToggleState_On : ToggleState_Off;
                    return S_OK;
                }

                // --- IValueProvider(읽기 전용) --------------------------------------------------------
                HRESULT STDMETHODCALLTYPE SetValue( LPCWSTR /*rangeValue*/ ) override { return makeNotSupported(); }
                HRESULT STDMETHODCALLTYPE get_Value( BSTR* pRetValue ) override
                {
                    *pRetValue = nullptr;
                    AccessibleInfo info{};
                    if ( copyInfo( info ) == false )
                        return makeElementNotAvailable();
                    *pRetValue = makeBstr( info._value );
                    return S_OK;
                }
                HRESULT STDMETHODCALLTYPE get_IsReadOnly( BOOL* pRetValue ) override
                {
                    // IValueProvider 와 IRangeValueProvider 가 같은 이름이라 한 구현이 둘 다 맡는다. 값 패턴은 늘 읽기 전용, 범위 패턴은 진행 막대만 읽기 전용이다.
                    AccessibleInfo info{};
                    if ( copyInfo( info ) == false )
                        return makeElementNotAvailable();
                    *pRetValue = ( info._bHasRange == false || ( info._states & AccessibleState::kReadOnly ) != 0 ) ? TRUE : FALSE;
                    return S_OK;
                }

                // --- IRangeValueProvider ------------------------------------------------------------
                HRESULT STDMETHODCALLTYPE SetValue( float64 rangeValue ) override
                {
                    if ( _pCore->_pUI == nullptr )
                        return makeElementNotAvailable();
                    return UIAccessibilityActions::setRangeValue( *_pCore->_pUI, _screen, _widget, static_cast<float32>( rangeValue ) ) ? S_OK : makeElementNotAvailable();
                }
                HRESULT STDMETHODCALLTYPE get_Value( float64* pRetValue ) override { return readRange( pRetValue, &AccessibleInfo::_rangeValue ); }
                HRESULT STDMETHODCALLTYPE get_Maximum( float64* pRetValue ) override { return readRange( pRetValue, &AccessibleInfo::_rangeMax ); }
                HRESULT STDMETHODCALLTYPE get_Minimum( float64* pRetValue ) override { return readRange( pRetValue, &AccessibleInfo::_rangeMin ); }
                HRESULT STDMETHODCALLTYPE get_SmallChange( float64* pRetValue ) override { return readRange( pRetValue, &AccessibleInfo::_rangeStep ); }
                HRESULT STDMETHODCALLTYPE get_LargeChange( float64* pRetValue ) override
                {
                    AccessibleInfo info{};
                    if ( copyInfo( info ) == false )
                        return makeElementNotAvailable();
                    *pRetValue = static_cast<float64>( info._rangeMax - info._rangeMin ) * kLargeChangeFraction;
                    return S_OK;
                }

            private:
                /** @brief 이 요소가 가리키는 위젯의 지금 접근성 정보입니다. 위젯이 없으면 false 입니다. */
                [[nodiscard]] bool copyInfo( AccessibleInfo& outInfo )
                {
                    const UIAccessibilitySnapshot* pSnapshot = _pCore->findSnapshot();
                    const optional<uint32>         node      = pSnapshot != nullptr ? pSnapshot->findNode( _screen, _widget ) : nullopt;
                    if ( node.has_value() == false )
                        return false;
                    outInfo = pSnapshot->_listNode[*node]._info;
                    return true;
                }

                HRESULT readRange( float64* pRetValue, float32 AccessibleInfo::* pMember )
                {
                    AccessibleInfo info{};
                    if ( copyInfo( info ) == false )
                        return makeElementNotAvailable();
                    *pRetValue = static_cast<float64>( info.*pMember );
                    return S_OK;
                }

                HRESULT runAction()
                {
                    if ( _pCore->_pUI == nullptr )
                        return makeElementNotAvailable();
                    return UIAccessibilityActions::invoke( *_pCore->_pUI, _screen, _widget ) ? S_OK : static_cast<HRESULT>( UIA_E_ELEMENTNOTENABLED );
                }

            private:
                Core*    _pCore;
                uint32   _screen;
                WidgetID _widget;
                LONG     _refCount;
                uint8    _bRoot : 1;
            };

            /** @brief `IUIAccessibilityBridge` 구현입니다. 창의 `WM_GETOBJECT` 훅과 알림 보내기를 맡는다. */
            class Bridge final : public IUIAccessibilityBridge
            {
            public:
                Bridge( UISubsystem& ui, GenericWindow& window )
                    : _pCore{ make_unique<Core>().release() } // 참조 수로 사는 객체다 — 마지막 `release()` 가 `sw_delete` 로 푼다
                    , _getObjectSubscription{}
                {
                    _pCore->_pUI           = &ui;
                    _pCore->_pWindow       = &window;
                    _getObjectSubscription = window.registerAccessibilityQueryHandler( SW_DELEGATE_METHOD( WindowAccessibilityQueryDelegate, &Bridge::handleGetObject, this ) );
                }

                ~Bridge() override
                {
                    _getObjectSubscription.reset(); // 이 다리가 건 칸만 놓는다(창이 먼저 사라졌으면 무효라 아무 일도 없다)
                    const HWND hwnd = _pCore->getHwnd();
                    if ( hwnd != nullptr )
                        (void)UiaReturnRawElementProvider( hwnd, 0, 0, nullptr ); // 창에 건 제공자를 푼다
                    (void)UiaDisconnectAllProviders();
                    _pCore->_pUI     = nullptr; // 클라이언트가 쥔 제공자는 이제 "요소 없음"으로 답한다
                    _pCore->_pWindow = nullptr;
                    _pCore->release();
                }

                Bridge( const Bridge& )            = delete;
                Bridge& operator=( const Bridge& ) = delete;

                bool isClientActive() const override { return UiaClientsAreListening() != FALSE; }

                void onUIUpdated() override { _pCore->_bSnapshotValid = SW_FALSE; }

                void notifyFocusChanged( const UIAccessibleFocus& previous, const UIAccessibleFocus& current ) override
                {
                    UIAccessibleFocusChange arrChange[2]{};
                    const uint32            changeCount = UIAccessibleFocus::listChanges( previous, current, arrChange );
                    for ( uint32 index = 0; index < changeCount; ++index )
                    {
                        const UIAccessibleFocusChange& change   = arrChange[index];
                        Element*                       pElement = createElement( *_pCore, change._screen, change._widget, false );
                        if ( change._bGained )
                        {
                            (void)UiaRaiseAutomationEvent( static_cast<IRawElementProviderSimple*>( pElement ), UIA_AutomationFocusChangedEventId );
                        }
                        else
                        {
                            // UIA 에는 포커스 잃음 이벤트가 없다 — 옛 요소의 HasKeyboardFocus 가 참에서 거짓으로 바뀐 것을 알린다.
                            // 출처: https://learn.microsoft.com/en-us/windows/win32/api/uiautomationcoreapi/nf-uiautomationcoreapi-uiaraiseautomationpropertychangedevent
                            VARIANT oldValue;
                            VARIANT newValue;
                            VariantInit( &oldValue );
                            VariantInit( &newValue );
                            setBool( oldValue, true );
                            setBool( newValue, false );
                            (void)UiaRaiseAutomationPropertyChangedEvent( static_cast<IRawElementProviderSimple*>( pElement ), UIA_HasKeyboardFocusPropertyId, oldValue, newValue );
                        }
                        pElement->Release();
                    }
                }

                void announce( string_view text, UIAnnouncePriority priority ) override
                {
                    Element* pRoot    = createElement( *_pCore, 0, kInvalidWidgetID, true );
                    BSTR     bstrText = makeBstr( text );
                    BSTR     bstrID   = SysAllocString( L"SWAnnouncement" );
                    // 급한 알림은 읽던 것을 끊고, 그 밖은 줄을 세운다(NotificationProcessing).
                    const NotificationProcessing processing = priority == UIAnnouncePriority::Assertive ? NotificationProcessing_ImportantMostRecent : NotificationProcessing_All;
                    (void)UiaRaiseNotificationEvent( static_cast<IRawElementProviderSimple*>( pRoot ), NotificationKind_Other, processing, bstrText, bstrID );
                    SysFreeString( bstrText );
                    SysFreeString( bstrID );
                    pRoot->Release();
                }

            private:
                /** @brief 창의 `WM_GETOBJECT` 입니다. UIA 루트 객체 요청이면 루트 제공자를 돌려줍니다. */
                bool handleGetObject( uintptr_t wParam, intptr_t lParam, intptr_t& outResult )
                {
                    if ( static_cast<LONG>( lParam ) != UiaRootObjectId )
                        return false;
                    const HWND hwnd = _pCore->getHwnd();
                    if ( hwnd == nullptr )
                        return false;
                    Element* pRoot = createElement( *_pCore, 0, kInvalidWidgetID, true );
                    outResult      = static_cast<intptr_t>( UiaReturnRawElementProvider( hwnd, wParam, static_cast<LPARAM>( lParam ), static_cast<IRawElementProviderSimple*>( pRoot ) ) );
                    pRoot->Release();
                    return true;
                }

            private:
                Core*        _pCore;
                Subscription _getObjectSubscription; ///< 창의 접근성 요청 칸(`WM_GETOBJECT`) 구독 — 다리가 사라지면 놓는다
            };
        };

        UIAAccessibilityBridgeInternal::Element* UIAAccessibilityBridgeInternal::createElement( Core& core, uint32 screen, WidgetID widget, bool bRoot )
        {
            return make_unique<Element>( core, screen, widget, bRoot ).release(); // COM 참조 수로 사는 객체다 — 마지막 `Release()` 가 푼다
        }
    } // namespace
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 역할마다의 UIA 컨트롤 형식 번호입니다(`None` 은 0 — 트리에 넣지 않는다). */
        constexpr auto kArrControlType = makeKeyedEnumTable<AccessibleRole, int32>( {
            {       AccessibleRole::None,                            0},
            {      AccessibleRole::Group,       UIA_GroupControlTypeId},
            {       AccessibleRole::Text,        UIA_TextControlTypeId},
            {      AccessibleRole::Image,       UIA_ImageControlTypeId},
            {     AccessibleRole::Button,      UIA_ButtonControlTypeId},
            {   AccessibleRole::CheckBox,    UIA_CheckBoxControlTypeId},
            {     AccessibleRole::Slider,      UIA_SliderControlTypeId},
            {AccessibleRole::ProgressBar, UIA_ProgressBarControlTypeId},
            {   AccessibleRole::ComboBox,    UIA_ComboBoxControlTypeId},
            { AccessibleRole::SpinButton,     UIA_SpinnerControlTypeId},
            {  AccessibleRole::TextInput,        UIA_EditControlTypeId},
            {       AccessibleRole::List,        UIA_ListControlTypeId},
        } );
    } // namespace

    int32 UIAAccessibility::getControlType( AccessibleRole role )
    {
        return kArrControlType[role];
    }

    unique_ptr<IUIAccessibilityBridge> UIAAccessibility::createBridge( UISubsystem& ui, GenericWindow& window )
    {
        return make_unique<UIAAccessibilityBridgeInternal::Bridge>( ui, window );
    }

    SW_REGISTER_UI_ACCESSIBILITY_BRIDGE( "UIAutomation", &UIAAccessibility::createBridge ); // Windows 클라이언트의 브리지(`UIAccessibilityBridgeFactory` 가 등록표에서 고른다)
} // namespace sw
