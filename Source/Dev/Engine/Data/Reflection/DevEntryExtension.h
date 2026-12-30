/**
 * @file DevEntryExtension.h
 * @brief 런타임 형식의 개발 명령 · 감시 값을 Dev 쪽에서 얹는 짝 클래스의 기반입니다(언리얼 `UCheatManagerExtension` 자리).
 * @details 개발 도구만 부르는 `FUNCTION( Watch | WallWatch | DevCommand )` 를 런타임 헤더에 두지 않는다. 키트의 짝 클래스는 `Dev/Features/<키트>/` 의 .cpp 하나이고, 이름은 대상에 두었을 때와 같이 찾는다.
 *          @code
 *          REFLECT()
 *          struct FooDevEntries final : DevEntryExtension<FooDevEntries, FooComponent>
 *          {
 *              REFLECT_BODY();
 *              FUNCTION( Watch = "…", Tooltip = "…" )
 *              int32 getCount() const { return kFooField<Count>.read( getTarget() ); } // 비공개 칸은 `PrivateField` 로 읽는다
 *          };
 *          @endcode
 *          등록 줄은 없다. 짝 클래스의 기본 생성자(생성 코드가 쓴다)가 기반의 정적 등록자를 끌어오므로 빠뜨릴 수 없다. 언리얼은 생성자에서 확장 대리자에 손으로 붙인다.
 *          짝 객체는 부를 때마다 만들고 버린다. 상태를 들지 않으므로 칸을 두지 않는다(필드 감시 값은 리플렉션 파서가 막는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/StaticAutoRegister.h"

#include "Foundation/Reflection/ReflectionInvoke.h"

namespace sw
{
    struct FunctionInfo;
    struct TypeInfo;

    /** @brief 짝 클래스 하나의 등록 줄입니다. `DevEntryExtension` 이 스스로 올린다(손으로 만들지 않는다). 게임 스레드와 모듈을 올리고 내리는 스레드에서만 만진다. */
    struct SW_DEV_ENGINE_API DevEntryExtensionRegistration
    {
        using AutoRegister     = SubscribeAutoRegister<DevEntryExtensionRegistration, const DevEntryExtensionRegistration*>;
        using FindTypeFunction = const TypeInfo* ( * )();
        using CallFunction     = ReflectCallResult ( * )( const FunctionInfo& function, void* pTarget, const vector<string>& listArgumentText, ReflectedValue* pOutResult, size_t firstArgument );

        FindTypeFunction _pFindExtensionType{ nullptr };
        FindTypeFunction _pFindTargetType{ nullptr }; ///< 대상의 모듈이 내려갔으면 nullptr 을 돌려준다
        CallFunction     _pCall{ nullptr };           ///< 대상 인스턴스를 얹은 짝 객체로 함수를 부른다

        /** @brief 줄을 올립니다. 정적 등록자(`AutoRegister`)만 부른다. */
        [[nodiscard]] static Subscription subscribe( const DevEntryExtensionRegistration* pRegistration );
        /** @brief 항목을 선언한 형식 @p declaringType 이 인스턴스를 찾을 형식입니다 — 짝 클래스면 대상, 아니면 그 형식 자신. 대상이 내려갔으면 nullptr 입니다. */
        static const TypeInfo* findTargetType( const TypeInfo& declaringType );
        /** @brief 형식 @p objectType(과 그 기반)을 대상으로 하는 짝 클래스를 @p outListType 에 담습니다(먼저 비운다). */
        static void collectExtensionTypes( const TypeInfo& objectType, vector<const TypeInfo*>& outListType );
        /** @brief `ReflectionInvoke::callWithText` 와 같고, @p declaringType 이 짝 클래스면 @p pInstance(대상)를 얹은 짝 객체로 부릅니다. */
        [[nodiscard]] static ReflectCallResult callWithText( const TypeInfo& declaringType, const FunctionInfo& function, void* pInstance, const vector<string>& listArgumentText,
                                                             ReflectedValue* pOutResult, size_t firstArgument = 0 );
    };

    /**
     * @class DevEntryExtension
     * @brief 짝 클래스의 기반입니다(파일 머리말). 항목은 `getTarget()` 으로 대상을 읽는다.
     * @tparam TExtension 이 기반을 잇는 짝 클래스 자신입니다(다른 형식을 적으면 생성자가 비공개라 컴파일되지 않는다)
     * @tparam TTarget 항목을 얹을 `REFLECT` 형식입니다 — 컴포넌트나, 이름이 형식 이름과 같은 서브시스템
     */
    template <typename TExtension, typename TTarget>
    class DevEntryExtension
    {
    protected:
        /** @brief 지금 부르는 대상입니다. 정적 항목은 대상이 없어 부르지 못한다(인스턴스가 없다). */
        TTarget& getTarget() const { return *_pTarget; }

    private:
        friend TExtension;

        DevEntryExtension() noexcept
            : _pTarget{ nullptr }
        {
            static_cast<void>( &s_selfRegistration ); // 템플릿의 정적 멤버는 쓰는 곳이 있어야 만들어진다
        }

        static ReflectCallResult callOnTarget( const FunctionInfo& function, void* pTarget, const vector<string>& listArgumentText, ReflectedValue* pOutResult, size_t firstArgument )
        {
            TExtension extension;
            static_cast<DevEntryExtension&>( extension )._pTarget = static_cast<TTarget*>( pTarget );
            return ReflectionInvoke::callWithText( function, static_cast<void*>( &extension ), listArgumentText, pOutResult, firstArgument );
        }

    private:
        /** @brief 등록 줄과 등록자를 한 정적 객체에 둡니다. 다른 DLL 이 내보낸 함수의 주소는 실행 때 채워지고 템플릿 정적 멤버끼리는 초기화 순서가 없어, 따로 두면 등록자가 빈 줄을 올릴 수 있다. */
        struct SelfRegistration
        {
            const DevEntryExtensionRegistration               _registration;
            const DevEntryExtensionRegistration::AutoRegister _autoRegister;

            SelfRegistration() noexcept
                : _registration{ &TExtension::StaticType, &TTarget::StaticType, &DevEntryExtension::callOnTarget }
                , _autoRegister{ &_registration }
            {
            }
        };
        static inline const SelfRegistration s_selfRegistration{};

        TTarget* _pTarget; ///< `callOnTarget` 이 부르기 전에 채운다
    };
} // namespace sw
