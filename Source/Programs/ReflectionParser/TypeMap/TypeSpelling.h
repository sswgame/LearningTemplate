/**
 * @file TypeSpelling.h
 * @brief ReflectionParser 의 형식 철자 다루기(`<>` 밖 쉼표 분할 · 범위 이름 나누기 · 잇기)
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) TypeSpelling — 템플릿 인자 토큰 분할 · 범위 이름
    // ------------------------------------------------------------------------------
    /** @brief 형식 철자 · 범위 이름 다루기(`<>` 밖 쉼표 분할 · 범위 이름 나누기 · 잇기) */
    struct TypeSpelling
    {
        /** @brief 엔진 이름공간 머리(`sw::`)입니다. 이름 표 찾기는 이것을 떼고 한 번 더 찾고, 생성기는 `sw` 바로 아래 타입을 이것으로 가른다. */
        static constexpr string_view kEngineScopePrefix = "sw::";

        /** @brief `<>` · `()` 밖의 `,` 만 분할하고 각 토큰을 trim 합니다(`map<K, V>` · builtins 의 Layout 칸 `f32(_x,_y)` 가 한 토큰). */
        static vector<string> splitCommaRespectingAngles( string_view inner )
        {
            vector<string> listResult;
            for ( const string_view token : StringUtil::split( inner, ",", { ._bTrim = true, ._bDropEmpty = true, ._bracketPairs = "<>()" } ) )
            {
                listResult.emplace_back( token );
            }
            return listResult;
        }

        /** @brief FQN(예: "sw::EState::Idle")에서 말단 식별자 이름("Idle")을 추출합니다. */
        static string_view scopeLeaf( string_view fqn ) { return constant::reflection::getScopeLeaf( StringUtil::trim( fqn ) ); }

        /** @brief 바깥 범위와 잎을 `::` 로 잇습니다(`sw::Foo` + `_bar` → `sw::Foo::_bar`). 별칭 키 · 오류 글의 `타입::멤버` 가 함께 쓴다. */
        static string joinScope( const string_view outer, const string_view leaf )
        {
            const string_view delimiter = constant::reflection::kScopeDelimiter;
            string            joined;
            joined.reserve( outer.size() + delimiter.size() + leaf.size() );
            joined.append( outer.data(), outer.size() );
            joined.append( delimiter.data(), delimiter.size() );
            joined.append( leaf.data(), leaf.size() );
            return joined;
        }

        /** @brief `stem<a, b>` 꼴로 잇습니다. 인자를 하나씩 바꾼 뒤 다시 짜는 쪽(`TypeNameMap::normalize` · 별칭 벗기기)이 함께 쓴다. */
        static string joinTemplate( const string_view stem, const vector<string>& listArgument )
        {
            const string arguments = StringUtil::join( listArgument, ", " );
            string       joined;
            joined.reserve( stem.size() + arguments.size() + 2 );
            joined.append( stem.data(), stem.size() );
            joined.push_back( '<' );
            joined.append( arguments.data(), arguments.size() );
            joined.push_back( '>' );
            return joined;
        }

        /** @brief 이름에 `::` 가 있는지 봅니다(`Ns::kX`, `Enum::Value`). */
        static bool isQualified( const string_view name ) { return name.find( constant::reflection::kScopeDelimiter ) != string_view::npos; }

        /**
         * @brief 이름을 마지막 `::` 앞뒤로 나눠 잎(`a::b::C` → `C`)을 돌려주고 바깥(`a::b`)을 @p outOuter 에 둡니다. `::` 가 없으면 바깥은 비고 이름 전체가 잎입니다.
         * @details 끝이 `::` 면 잎이 빈다. `scopeLeaf` 는 이때 이름 그대로를 돌려주고 앞뒤 공백도 떼므로 이름을 그대로 다루는 자리는 이것을 쓴다.
         */
        static string_view splitLastScope( const string_view name, string_view& outOuter )
        {
            const string_view delimiter = constant::reflection::kScopeDelimiter;
            const size_t      separator = name.rfind( delimiter );
            if ( separator == string_view::npos )
            {
                outOuter = {};
                return name;
            }
            outOuter = name.substr( 0, separator );
            return name.substr( separator + delimiter.size() );
        }

        /** @brief 이름을 `::` 마다 나눈 조각입니다(`A::B::kX` → A · B · kX). 빈 조각도 남깁니다(꼴 검사가 거절하게). */
        static vector<string_view> splitScopes( string_view name )
        {
            vector<string_view> listPart;
            const string_view   delimiter = constant::reflection::kScopeDelimiter;
            for ( size_t separator = name.find( delimiter ); separator != string_view::npos; separator = name.find( delimiter ) )
            {
                listPart.push_back( name.substr( 0, separator ) );
                name.remove_prefix( separator + delimiter.size() );
            }
            listPart.push_back( name );
            return listPart;
        }

        /** @brief 식별자를 `::` 로만 이은 C++ 이름(`kMaxX`, `Ns::kMaxX`)인지 봅니다. 빈 조각 · 부호 · 공백은 거절합니다. */
        static bool isScopedIdentifier( const string_view name )
        {
            for ( const string_view part : splitScopes( name ) )
            {
                if ( StringUtil::isIdentifier( part ) == false )
                    return false;
            }
            return true;
        }
    };
} // namespace sw
