/**
 * @file UIViewModel.h
 * @brief 화면이 보여 주는 데이터(뷰모델)입니다. 게임 코드가 값을 넣고 바뀐 필드를 알립니다(UE5 MVVM 의 ViewModel 과 FieldNotify 에 해당).
 * @details UI 폴더 본체가 아니라 서버도 짓는 `UI/Interface` 에 둔다 — 게임 코드가 뷰모델을 들고 값을 넣는데, 그 게임 코드는 UI 를 짓지 않는 전용 서버도 짓는다.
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

#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <type_traits>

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

    /**
     * @class UIViewModel
     * @brief 화면이 보여 주는 데이터입니다. 필드는 리플렉션 PROPERTY 이고, 바뀐 필드를 알리면 그 필드에 묶인 위젯 필드만 다음 바인딩 단계에서 갱신합니다.
     * @details 위젯은 뷰모델을 모르고 바인딩(문서의 `{bind:필드}`)만 안다. 값은 `set`(· `setShown` · `setRatio` · `setCeil`)으로 넣고, 값이 같으면 알리지 않는다.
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
         * @brief 칸 @p inoutField 에 @p value 를 넣고, 바뀌었으면 그 칸을 알립니다. 바뀌었으면 true 입니다. 값이 같으면 비교 하나로 끝나 매 프레임 불러도 된다.
         * @details 알릴 이름은 칸의 주소로 리플렉션에서 찾는다(바뀐 때만). 이름을 글자로 다시 적지 않으므로 멤버 이름을 바꿔도 바인딩이 조용히 멈추지 않는다
         *          (언리얼 `UE_MVVM_SET_PROPERTY_VALUE` 는 칸마다 세터를 손으로 적는다 — 여기는 칸 선언 하나가 전부다).
         *          @p inoutField 는 이 뷰모델의 `PROPERTY` 멤버여야 하고 아니면 치명 오류다. 칸에 직접 대입하면 알림이 없어 화면이 바뀌지 않는다 — 쓰기는 이 길 하나다.
         *          값 인자에서는 형식을 추론하지 않아, 칸 형식으로 바뀌는 값(`uint32` → `int32` 칸)을 그대로 받는다.
         */
        template <typename FieldType>
        bool set( FieldType& inoutField, const std::common_type_t<FieldType>& value )
        {
            if ( inoutField == value )
                return false;
            inoutField = value;
            notifyFieldChanged( requireFieldName( &inoutField ) );
            return true;
        }
        /** @brief 글 칸의 `set` 입니다. 같으면 `string` 을 만들지 않는다(프레임마다 부르는 HUD 갱신이 임시 `string` 을 할당하지 않게 한다). */
        bool set( string& inoutField, string_view value )
        {
            if ( string_view{ inoutField } == value )
                return false;
            inoutField = string( value ); // 바뀔 때만 만든다
            notifyFieldChanged( requireFieldName( &inoutField ) );
            return true;
        }
        /** @brief 보임 칸 @p inoutField 를 `toHUDVisibility( bShown )` 으로 넣습니다(`set`). */
        bool setShown( WidgetVisibility& inoutField, bool bShown ) { return set( inoutField, toHUDVisibility( bShown ) ); }
        /** @brief 비율 칸 @p inoutField 에 @p ratio 를 0 ~ 1 로 잘라 넣습니다(`set`). */
        bool setRatio( float32& inoutField, float32 ratio );
        /** @brief 보이는 정수 칸 @p inoutField 에 @p value 를 올림해 넣습니다(남은 시간 0.2 초는 1 로 보인다). 음수는 0 입니다(`set`). */
        bool setCeil( int32& inoutField, float32 value );

        /** @brief 마지막 알림의 번호입니다(알린 적 없으면 0). 알릴 때마다 오릅니다. */
        uint64 getChangeSerial() const { return _changeSerial; }
        /** @brief 필드 @p field 가 마지막으로 알려진 번호입니다(알린 적 없으면 0). */
        uint64 findFieldChangeSerial( const hashed_string& field ) const;

        /** @brief 이 뷰모델을 보는 쪽(바인딩 집합 · HUD)을 등록하고 그 구독을 돌려줍니다(지울 때 알립니다). 받는 쪽 하나에 구독 하나입니다. 구독이 사라지면 빠진다. */
        [[nodiscard]] Subscription subscribeListener( IUIViewModelListener& listener )
        {
            return _onDestroyed.add( SW_DELEGATE_METHOD( DestroyedFunction, &IUIViewModelListener::onViewModelDestroyed, &listener ) );
        }

        /**
         * @brief HUD 장식의 보임 여부를 보임 칸 값으로 바꿉니다. 보이면 클릭을 받지 않고(`HitTestInvisible`), 숨으면 공간도 차지하지 않습니다(`Collapsed`).
         * @details 뷰모델마다 같은 삼항식을 복사하지 않게 열거형 옆에 한 벌 둔다(언리얼 MVVM 의 bool → ESlateVisibility 변환 함수 자리).
         */
        [[nodiscard]] static constexpr WidgetVisibility toHUDVisibility( const bool bShown )
        {
            return bShown ? WidgetVisibility::HitTestInvisible : WidgetVisibility::Collapsed;
        }

    private:
        /** @struct FieldChange @brief 필드 하나의 마지막 알림 번호입니다. */
        struct FieldChange
        {
            hashed_string _field;
            uint64        _serial{};
        };

        /** @brief 이 뷰모델의 `PROPERTY` 멤버 @p pField 의 이름입니다(알림 단위는 맨 위 칸이다). 그런 칸이 없으면 치명 오류입니다. */
        const hashed_string& requireFieldName( const void* pField ) const;

    private:
        using DestroyedFunction = Delegate<void( UIViewModel& )>;

        vector<FieldChange> _listFieldChange; ///< 필드마다 한 줄입니다(중복 없이 필드 수만큼만 늘어납니다).
        uint64              _changeSerial;
        /// 이 뷰모델을 보는 쪽의 `onViewModelDestroyed` 입니다. 알림 안에서 다른 관찰자를 풀어도 풀린 쪽은 불리지 않는다(멀티캐스트 델리게이트의 순회 중 해제 규칙, 언리얼 `TMulticastDelegate` 와 같은 자리).
        /// 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다.
        MulticastDelegate<void( UIViewModel& )> _onDestroyed;
    };
} // namespace sw
