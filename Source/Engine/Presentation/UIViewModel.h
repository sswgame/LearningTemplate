/**
 * @file Engine/Presentation/UIViewModel.h
 * @brief 화면이 보여 주는 데이터(뷰모델)입니다. 게임 코드가 값을 넣고 바뀐 필드를 알립니다(UE5 MVVM 의 ViewModel 과 FieldNotify 에 해당).
 * @details UI 폴더가 아니라 표현 폴더(`Engine/Presentation`)에 둔다 — 게임 코드가 뷰모델을 들고 값을 넣는데, 그 게임 코드는 UI 를 짓지 않는 전용 서버도 짓는다.
 *          언리얼도 필드 통지(`INotifyFieldValueChanged`)는 UMG 가 아니라 CoreUObject 에 있다(기억). 관찰자(UI 의 바인딩 집합)는 `IUIViewModelListener` 로 단다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Presentation/WidgetVisibility.h"

#include "Foundation/Reflection/ReflectionMacros.h"

/**
 * @brief 뷰모델 멤버 @p member 에 @p value 를 넣고 바뀌었으면 그 멤버 이름의 필드를 알립니다(`UIViewModel::setField`). 바뀌었으면 true 입니다.
 * @details 필드 이름을 멤버 토큰에서 만든다. 이름 글자를 따로 적으면 멤버 이름을 바꿀 때 어긋나도 컴파일되고 바인딩만 조용히 멈춘다(언리얼 `UE_MVVM_SET_PROPERTY_VALUE` 와 같은 자리).
 */
#define SW_SET_VIEW_MODEL_FIELD( member, value ) setField( member, value, #member )
/** @brief 보임 칸 @p member 를 @p bShown 으로 넣습니다(`UIViewModel::setShown`). 필드 이름은 `SW_SET_VIEW_MODEL_FIELD` 와 같이 멤버 토큰에서 만든다. */
#define SW_SET_VIEW_MODEL_SHOWN( member, bShown ) setShown( member, bShown, #member )
/** @brief 비율 칸 @p member 에 @p ratio 를 0 ~ 1 로 잘라 넣습니다(`UIViewModel::setRatio`). */
#define SW_SET_VIEW_MODEL_RATIO( member, ratio ) setRatio( member, ratio, #member )

namespace sw
{
    struct TypeInfo;

    class UIViewModel;

    /** @class IUIViewModelListener @brief 뷰모델을 보는 쪽(UI 의 바인딩 집합)입니다. 뷰모델이 먼저 지워지면 알림을 받습니다. */
    class IUIViewModelListener
    {
    public:
        virtual ~IUIViewModelListener() = default;

        /** @brief @p viewModel 이 지워집니다. 묶은 것을 풉니다. */
        virtual void onViewModelDestroyed( UIViewModel& viewModel ) = 0;
    };
} // namespace sw

namespace sw
{
    /**
     * @class UIViewModel
     * @brief 화면이 보여 주는 데이터입니다. 필드는 리플렉션 PROPERTY 이고, 바뀐 필드를 알리면 그 필드에 묶인 위젯 필드만 다음 바인딩 단계에서 갱신합니다.
     * @details 위젯은 뷰모델을 모르고 바인딩(문서의 `{bind:필드}`)만 안다. 세터 도우미 `setField` 는 값이 같으면 알리지 않는다.
     *          알림은 번호(단조 증가)로 남는다. 같은 프레임에 같은 필드를 여러 번 알려도 바인딩 단계는 한 번만 쓴다. 화면 여럿이 한 뷰모델을 공유할 수 있다.
     *
     *          파생 클래스는 `REFLECT()` 를 붙이고 `getTypeInfo()` 를 자기 `StaticType()` 으로 재정의한다(위젯과 같은 규칙이며 RTTI 는 쓰지 않는다).
     *          수명: 게임이 소유한다. 묶인 화면보다 먼저 지워지면 그 화면들의 바인딩이 이 뷰모델을 해제한다(지운 뒤 위젯 값은 그대로 남는다). 게임 스레드에서만 쓴다.
     */
    REFLECT( Abstract )
    class SW_API UIViewModel
    {
    public:
        REFLECT_BODY();

        UIViewModel();
        virtual ~UIViewModel();
        UIViewModel( const UIViewModel& )            = delete;
        UIViewModel& operator=( const UIViewModel& ) = delete;

        /** @brief 동적 리플렉션 타입입니다. 파생 클래스는 자기 `StaticType()` 을 반환하도록 재정의합니다. */
        virtual const TypeInfo* getTypeInfo() const;

        /** @brief 필드 @p field(PROPERTY 이름)가 바뀌었음을 알립니다. 묶인 위젯 필드는 다음 바인딩 단계에서 한 번 갱신됩니다. */
        void notifyFieldChanged( const hashed_string& field );
        /**
         * @brief 값이 다르면 @p inoutField 에 넣고 @p field 를 알립니다(세터 도우미). 바뀌었으면 true 입니다.
         * @details 필드 이름이 멤버 이름과 같으면 `SW_SET_VIEW_MODEL_FIELD( _member, value )` 를 쓴다(이름을 글자로 다시 적지 않는다).
         */
        template <typename ValueType>
        bool setField( ValueType& inoutField, const ValueType& value, const hashed_string& field )
        {
            if ( inoutField == value )
                return false;
            inoutField = value;
            notifyFieldChanged( field );
            return true;
        }

        /**
         * @brief 글 필드를 @p value 로 바꿉니다. 같으면 `string` 을 만들지 않는다(프레임마다 부르는 HUD 세터가 임시 `string` 을 할당하지 않게 한다).
         */
        bool setField( string& inoutField, string_view value, const hashed_string& field )
        {
            if ( string_view{ inoutField } == value )
                return false;
            inoutField = string( value ); // 바뀔 때만 만든다
            notifyFieldChanged( field );
            return true;
        }

        /** @brief 마지막 알림의 번호입니다(알린 적 없으면 0). 알릴 때마다 오릅니다. */
        uint64 getChangeSerial() const { return _changeSerial; }
        /** @brief 필드 @p field 가 마지막으로 알려진 번호입니다(알린 적 없으면 0). */
        uint64 findFieldChangeSerial( const hashed_string& field ) const;

        /** @brief 이 뷰모델을 보는 쪽(바인딩 집합 · HUD)을 등록하고 그 구독을 돌려줍니다(지울 때 알립니다). 받는 쪽 하나에 구독 하나입니다. 구독이 사라지면 빠진다. */
        [[nodiscard]] Subscription registerObserver( IUIViewModelListener& listener )
        {
            return _onDestroyed.add( SW_DELEGATE_METHOD( DestroyedFunction, &IUIViewModelListener::onViewModelDestroyed, &listener ) );
        }

    protected:
        /** @brief 보임 칸 @p inoutField 를 `toHUDVisibility( bShown )` 으로 바꾸고 바뀌었으면 @p field 를 알립니다. `SW_SET_VIEW_MODEL_SHOWN` 으로 부른다. */
        bool setShown( WidgetVisibility& inoutField, bool bShown, const hashed_string& field )
        {
            return setField( inoutField, toHUDVisibility( bShown ), field );
        }
        /** @brief 비율 칸 @p inoutField 를 @p ratio 를 0 ~ 1 로 자른 값으로 바꾸고 바뀌었으면 @p field 를 알립니다. `SW_SET_VIEW_MODEL_RATIO` 로 부른다. */
        bool setRatio( float32& inoutField, float32 ratio, const hashed_string& field );

    private:
        /** @struct FieldChange @brief 필드 하나의 마지막 알림 번호입니다. */
        struct FieldChange
        {
            hashed_string _field;
            uint64        _serial{};
        };

    private:
        using DestroyedFunction = Delegate<void( UIViewModel& )>;

        vector<FieldChange> _listFieldChange; ///< 필드마다 한 줄입니다(중복 없이 필드 수만큼만 늘어납니다).
        uint64              _changeSerial;
        /// 이 뷰모델을 보는 쪽의 `onViewModelDestroyed` 입니다. 알림 안에서 다른 관찰자를 풀어도 풀린 쪽은 불리지 않는다(멀티캐스트 델리게이트의 순회 중 해제 규칙, 언리얼 `TMulticastDelegate` 와 같은 자리).
        /// 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다.
        MulticastDelegate<void( UIViewModel& )> _onDestroyed;
    };
} // namespace sw
