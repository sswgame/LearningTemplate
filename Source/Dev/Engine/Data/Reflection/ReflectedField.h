/**
 * @file ReflectedField.h
 * @brief 개발 도구 · 에디터가 런타임 형식의 비공개 칸 하나를 읽고 쓰는 상수입니다. 칸 이름과 형식을 한 곳에 묶고, 이름이 틀린 상수를 기동 때 찾습니다.
 * @details 도구만 읽는 값에 런타임 getter 를 두지 않는다. 멤버에 `PROPERTY( NoSave )` 를 달고 읽는 .cpp 에 상수 하나를 둔다.
 *          `const ReflectedField<AnimationSubsystem, uint32> kActiveMeshCount{ "_activeMeshCount" };`
 *          칸 이름은 글이라 컴파일러가 못 본다. 그래서 상수마다 스스로 목록(`ReflectedFieldEntry::getEntries`)에 오르고, DevTools 가 기동하며 그때까지 오른 것을 풀어 본다(`resolveAll`). 모듈을 모두 올린 단위 테스트가 같은 것을 불러 전부를 본다.
 *          언리얼은 에디터가 `GET_MEMBER_NAME_CHECKED` 로 이름을 컴파일 때 보지만 접근 검사를 받아 비공개 멤버에는 못 쓴다.
 *          테스트는 이름을 바로 적는 `ReflectedFieldRead` 를 쓴다. 칸은 읽을 때마다 이름으로 찾으므로 원소마다 도는 곳은 목록을 참조로 한 번만 받는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Registry/StaticAutoRegister.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectedValue.h"

namespace sw
{
    /** @struct ReflectedFieldEntry @brief `ReflectedField` 상수 하나의 등록 줄입니다. 줄은 상수가 든다. */
    struct SW_DEV_ENGINE_API ReflectedFieldEntry
    {
        /** @brief 상수가 드는 정적 등록자입니다(모듈이 내려가면 함께 빠진다). */
        using AutoRegister     = SubscribeAutoRegister<ReflectedFieldEntry, const ReflectedFieldEntry*>;
        using FindTypeFunction = const TypeInfo* ( * )();

        const utf8*         _pName{ nullptr };                           ///< 멤버 이름(`_activeMeshCount`)
        FindTypeFunction    _pFindType{ nullptr };                       ///< 칸을 선언한 형식(또는 그 파생)의 형식 정보
        ReflectBuiltinIndex _builtinIndex{ ReflectBuiltinIndex::kNone }; ///< 상수가 적은 값 형식의 내장 타입 자리. 내장 타입이 아니면 `kNone`

        /** @brief 살아 있는 상수의 목록입니다(등록 순서). 정적 초기화 · 모듈 등록 · 게임 스레드에서만 만진다. */
        static RegistrationList<const ReflectedFieldEntry>& getEntries();
        [[nodiscard]] static Subscription                   subscribe( const ReflectedFieldEntry* pEntry );
        /** @brief 올라 있는 상수를 모두 풀어 봅니다. 이름이 없거나 값 형식이 다르면 치명 오류입니다. */
        static void resolveAll();

        /**
         * @brief 칸을 찾아 값 형식을 견주고, 다르면 그 까닭을 냅니다(같으면 빈 글). 칸이 없으면 치명 오류입니다(`TypeInfo::requireCodeProperty`).
         * @details 내장 타입인 칸만 견준다. 그 밖의 칸은 선언에 적은 글만 있어(별칭 · 줄인 이름) 형식이 같은지 답하지 못한다. 비트 필드는 `bool` 로 읽어 뺀다.
         */
        [[nodiscard]] string describeTypeMismatch() const;
    };

    /**
     * @class ReflectedField
     * @brief @p TObject 의 칸 하나입니다(파일 머리말). @p TValue 는 멤버의 선언 형식 그대로 적고, 비트 필드 깃발만 `bool` 로 적는다.
     */
    template <typename TObject, typename TValue>
    class ReflectedField
    {
    public:
        using Object = TObject;
        using Value  = TValue;

        explicit ReflectedField( const utf8* pName, source_location site = source_location::current() ) noexcept
            : _entry{ pName, &ReflectedFieldRead::findTypeInfo<TObject>, ReflectBuiltinOf<TValue>::kIndex }
            , _autoRegister{ &_entry, site }
        {
        }

        /** @brief 값 사본입니다. 비트 필드 깃발은 이것으로만 읽는다. */
        TValue read( const TObject& object ) const { return ReflectedFieldRead::read<TValue>( object, _entry._pName ); }
        /** @brief 칸의 참조입니다. 목록 · 원자 값 · 포인터처럼 사본을 뜨지 않을 값에 쓴다. */
        const TValue& readReference( const TObject& object ) const { return ReflectedFieldRead::readReference<TValue>( object, _entry._pName ); }
        void          write( TObject& object, const TValue& value ) const { ReflectedFieldRead::write<TValue>( object, _entry._pName, value ); }
        /** @brief 고칠 수 있는 칸의 참조입니다. */
        TValue& edit( TObject& object ) const { return ReflectedFieldRead::edit<TValue>( object, _entry._pName ); }

    private:
        ReflectedFieldEntry               _entry;
        ReflectedFieldEntry::AutoRegister _autoRegister;
    };
} // namespace sw
