/**
 * @file EnumNameCache.h
 * @brief 리플렉션 `ENUM()` 열거자의 이름을 읽고(`EnumNameCache::getEnumName`), 이름 글을 열거자로 되돌립니다(`EnumNameCache::tryParseEnum`).
 * @details 열거형마다 이름 배열과 `toString` 을 손으로 두지 않습니다. `ENUM()` 을 붙이면 코드 생성기가 이름을 등록하고, 이 함수가 그 이름을 돌려줍니다.
 *          언리얼 `UEnum::GetValueAsString`, Godot 의 `VARIANT_ENUM_CAST` + ClassDB 열거 상수와 같은 자리입니다.
 *          철자가 열거자 이름과 다른 와이어 · 데이터 문자열(`AdminRole` 의 `"viewer"`)은 열거자 옆 `ENUMERATOR( Text = "viewer" )` 에 적고 `EnumNameCache::getEnumText` · `EnumNameCache::tryParseEnumText` 로 읽습니다(열거 + 손 이름 표를 두지 않는다).
 *          열거자마다 드는 값(깃발 · 수 · 구조체)도 표를 따로 두지 않고 `ENUM( Data = "형식" )` 과 `ENUMERATOR( Data = { … } )` 에 적어 `EnumNameCache::getEnumData<형식>` 으로 읽습니다.
 *          엔진 서비스(TypeRegistry) 없이 도는 곳(크래시 보고 프로세스 · Core)과 컴파일 때 읽는 표(`constexpr`)는 그 글과 값을 못 읽습니다. 이름은 `kArrEnumeratorName<E>`(Core/Container/EnumArray.h)로 얻고 값은 제 표를 둡니다.
 *          레지스트리는 엔진 범위의 `TypeRegistry` 이므로 Engine 밖(GameFramework · Editor · 게임)에서도 범위를 몰라도 씁니다.
 *
 *          템플릿 `EnumNameCache::getEnumName<E>` 는 찾은 `EnumInfo` 를 열거형마다 함수 지역 캐시(`EnumNameCache`)에 둡니다. 호출마다 잠금과 해시 맵 조회를 하지 않습니다.
 *          열거자 값이 `0..N-1` 로 빈틈없으면 이름도 목록 인덱스로 찾습니다(`EnumInfo::_listDenseName`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Hash/Hash.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeLookupCache.h"

namespace sw
{

    /**
     * @brief 열거형 하나의 `findEnumByTypeFullyQualifiedName` 결과를 타입 테이블 세대와 함께 기록해 두는 캐시입니다.
     * @details `EnumInfo` 의 주소는 레지스트리 안에서 고정이지만(묘비), 모듈 해제는 정규 이름 조회를 nullptr 로 바꾸고 레지스트리 파괴는 객체를 지웁니다.
     *          둘 다 세대(`TypeRegistry::getGeneration`)를 올리므로, 세대가 그대로일 때만 기록한 답을 씁니다. 답과 세대는 한 쌍으로 기록합니다
     *          (`TypeCacheSlot`, `TypeLookupCache` 와 같은 칸). 찾지 못한 답도 기록하고, 열거형 등록 · 별칭이 세대를 올려 다시 찾게 합니다.
     */
    struct SW_API EnumNameCache
    {
        static constexpr const utf8* kUnknownName = "Unknown"; ///< 표시용 `getEnumName` 이 이름을 찾지 못했을 때 돌려주는 글입니다

        /**
         * @brief @p enumTypeFullyQualifiedName(`ReflectTypeName::typeFullyQualifiedName<E>()` 또는 등록 이름)의 @p value 이름입니다. 엔진 서비스가 없거나 등록되지 않았거나 범위 밖이면 nullptr 입니다.
         * @details 표시용 `EnumNameCache::getEnumName<E>` 과 달리 대신 쓸 이름이 없습니다. 형식을 실행 중에만 아는 곳(감시 값)과, 값이 선언된 열거자인지 가려야 하는 곳(`GimmickNodeRegistry`)이 씁니다.
         */
        static const utf8* findEnumName( const hashed_string& enumTypeFullyQualifiedName, int64 value );

        /** @brief @p pInfo 의 값 @p value 에 적은 표시 메타(`ENUMERATOR( … )`)입니다. 정보가 없거나 범위 밖이거나 적지 않았거나 배포(메타 없음)면 기본값입니다. 템플릿 `EnumNameCache::getEnumeratorEditorMetadata` 를 씁니다. */
        static const EnumeratorEditorMetadata& findEnumValueEditorMetadata( const EnumInfo* pInfo, int64 value );

        /**
         * @brief `tryParseEnum` 이 열거형 정보를 찾지 못했을 때 오류(id `Reflection.EnumInfoMissing`)를 남깁니다. 까닭(엔진 서비스가 없다 · `ENUM()` 이 없다)을 함께 적는다.
         * @details 글 읽기는 TypeRegistry 가 묶인 호스트에서만 된다. 묶지 않은 도구가 데이터를 읽으면 모든 값이 "모르는 이름" 으로 지는데, 그 알림만으로는 데이터 탓으로 보인다.
         */
        static void reportMissing( const hashed_string& enumTypeFullyQualifiedName );

        /**
         * @brief @p pInfo 의 값 @p value 에 적은 고정 글(`ENUMERATOR( Text = … )`)입니다. 정보가 없거나 선언된 열거자가 아니거나 글을 적지 않은 열거형이면 치명 오류로 멈춥니다. 템플릿 `getEnumText` 를 씁니다.
         * @details 글은 와이어 · 데이터에 나가는 값이라 대신 쓸 글이 없다(`getEnumName` 의 `"Unknown"` 같은 표시용 대체를 두면 그 글이 저장 · 전송된다).
         */
        static const utf8* requireEnumText( const EnumInfo* pInfo, int64 value, const hashed_string& enumTypeFullyQualifiedName );

        /**
         * @brief @p pInfo 의 열거자 값 배열(`ENUMERATOR( Data = … )`)입니다. 정보가 없거나 값을 적지 않은 열거형이거나 원소 형식이 @p typeKey 가 아니거나 @p value 가 배열 밖이면 치명 오류로 멈춥니다. 템플릿 `getEnumData` 를 씁니다.
         */
        static const void* requireEnumData( const EnumInfo* pInfo, int64 value, uint64 typeKey, const hashed_string& enumTypeFullyQualifiedName );

        /** @brief 열거형 @p E 의 EnumInfo 입니다. `ENUM()` 이 없거나 엔진 서비스가 없으면 nullptr 입니다. 캐시는 열거형마다 이 함수에 하나이고 아래 템플릿이 함께 쓴다. */
        template <typename E>
        static const EnumInfo* findEnumInfo()
        {
            static_assert( std::is_enum_v<E>, "EnumNameCache::findEnumInfo requires an enum type" );
            static const EnumNameCache s_cache;
            return s_cache.find( ReflectTypeName::typeFullyQualifiedName<E>() );
        }

        /** @brief @p value 의 표시 메타(`ENUMERATOR( Color = … )`)입니다. 에디터가 값마다 색 · 단위 · 기호를 switch 로 고르지 않고 이것을 읽는다. 표시 글은 `LocalizedText::findEnum` 이다. */
        template <typename E>
        static const EnumeratorEditorMetadata& getEnumeratorEditorMetadata( E value )
        {
            return findEnumValueEditorMetadata( findEnumInfo<E>(), static_cast<int64>( value ) );
        }

        TypeCacheSlot<EnumInfo> _slot;

        /** @brief @p enumTypeFullyQualifiedName 의 EnumInfo 입니다. 엔진 서비스가 없거나 등록되지 않았으면 nullptr 입니다. */
        const EnumInfo* find( const hashed_string& enumTypeFullyQualifiedName ) const;

        /** @brief @p value 의 열거자 이름입니다. `ENUM()` 이 없거나 범위 밖(`Count` 포함)이면 `"Unknown"` 입니다. */
        template <typename E>
        static const utf8* getEnumName( E value )
        {
            const EnumInfo* pInfo = EnumNameCache::findEnumInfo<E>();
            const utf8*     pName = pInfo != nullptr ? pInfo->getCStringByValue( static_cast<int64>( value ) ) : nullptr;
            return pName != nullptr ? pName : EnumNameCache::kUnknownName;
        }

        /**
         * @brief 열거자 이름 글(철자 그대로, 비트플래그는 `A|B`)을 값으로 읽습니다. 모르는 이름 · 표식 열거자(`Invalid` · `Count`) · 등록되지 않은 열거형이면 빈 값입니다(마지막은 `EnumNameCache::reportMissing` 오류도 남긴다).
         * @details 예전 `TypeRegistry` 의 문자열 → 열거자 함수는 실패하면 Invalid(없으면 0)를 채워 돌려줘, 결과를 버린 자리가 모르는 이름을 조용히 첫 열거자로 읽었다.
         */
        template <typename E>
        [[nodiscard]] static optional<E> tryParseEnum( string_view text )
        {
            const EnumInfo* pInfo = EnumNameCache::findEnumInfo<E>();
            int64           value{ 0 };
            if ( pInfo == nullptr )
            {
                EnumNameCache::reportMissing( ReflectTypeName::typeFullyQualifiedName<E>() ); // 데이터 글이 틀린 것이 아니라 호스트 · 코드의 결함이다 — 부르는 쪽의 "모르는 이름" 알림과 가른다
                return nullopt;
            }
            if ( pInfo->tryParse( text, value ) == false )
                return nullopt;
            return static_cast<E>( value );
        }

        /**
         * @brief @p value 에 적은 고정 글(`Viewer ENUMERATOR( Text = "viewer" )`)입니다. 열거자 이름과 철자가 다른 와이어 · 데이터 · 표준 글을 열거자 옆 한 줄에 둔다(열거 + 손 이름 표 대신).
         * @details `ENUM()` 이 없거나 엔진 서비스(TypeRegistry)가 없거나 선언된 열거자가 아니면 치명 오류다. 돌려준 글은 그 열거형의 모듈을 다시 올리기 전까지 유효하다.
         */
        template <typename E>
        static const utf8* getEnumText( E value )
        {
            return EnumNameCache::requireEnumText( EnumNameCache::findEnumInfo<E>(), static_cast<int64>( value ), ReflectTypeName::typeFullyQualifiedName<E>() );
        }

        /**
         * @brief @p value 에 적은 값(`Shield ENUMERATOR( Data = { false, true } )`)입니다. @p TData 는 `ENUM( Data = "형식" )` 의 형식 그대로다.
         * @details 열거자마다 값을 고르는 손 표(`EnumArray::makeKeyed`)를 대신한다. `getEnumText` 처럼 등록이 없거나 형식이 다르거나 선언된 값이 아니면 치명 오류이고, 돌려준 참조는 그 열거형의 모듈을 내리기 전까지 유효하다.
         */
        template <typename TData, typename E>
        static const TData& getEnumData( E value )
        {
            const void* const pData = EnumNameCache::requireEnumData( EnumNameCache::findEnumInfo<E>(), static_cast<int64>( value ), Hash::computeTypeKey<TData>(), ReflectTypeName::typeFullyQualifiedName<E>() );
            return static_cast<const TData*>( pData )[static_cast<size_t>( value )];
        }

        /** @brief 고정 글(`ENUMERATOR( Text = … )`, 철자 그대로)을 값으로 읽습니다. 모르는 글 · 등록되지 않은 열거형이면 빈 값입니다(뒤쪽은 `EnumNameCache::reportMissing` 오류도 남긴다). 열거자 이름은 받지 않는다. */
        template <typename E>
        [[nodiscard]] static optional<E> tryParseEnumText( string_view text )
        {
            const EnumInfo* pInfo = EnumNameCache::findEnumInfo<E>();
            int64           value{ 0 };
            if ( pInfo == nullptr )
            {
                EnumNameCache::reportMissing( ReflectTypeName::typeFullyQualifiedName<E>() );
                return nullopt;
            }
            if ( pInfo->tryParseDeclaredText( text, value ) == false )
                return nullopt;
            return static_cast<E>( value );
        }
    };

} // namespace sw
