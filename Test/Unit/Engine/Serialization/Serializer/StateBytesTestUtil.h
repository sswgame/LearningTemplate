/**
 * @file StateBytesTestUtil.h
 * @brief 키트 시뮬레이션의 `writeState` 와 `readState` 테스트가 함께 쓰는 바이트 비교 · 결정성 확인과 손으로 꾸민 상태 바이트의 머리 · 본문 쓰기입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Memory/Memory.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include <cstring>

namespace sw
{
    /**
     * @struct StateBytesTestUtil
     * @brief 왕복과 같은 바이트 확인을 한 줄로 씁니다.
     */
    struct StateBytesTestUtil
    {
        static bool isSame( const Archive& lhs, const Archive& rhs ) { return lhs.getSize() == rhs.getSize() && std::memcmp( lhs.getData(), rhs.getData(), lhs.getSize() ) == 0; }

        /** @brief @p source 의 바이트를 @p outRestored 로 읽고, 다시 쓴 바이트가 처음과 같으면 true 입니다. */
        template <typename TState>
        [[nodiscard]] static bool roundTrips( const TState& source, TState& outRestored )
        {
            Archive written;
            source.writeState( written );
            Archive reading( written.getData(), written.getSize() );
            if ( outRestored.readState( reading ) == false )
                return false;
            Archive rewritten;
            outRestored.writeState( rewritten );
            return isSame( written, rewritten );
        }

        /** @brief @p written 의 바이트 전체를 @p outState 로 읽습니다. 손으로 꾸민 상태 바이트를 읽힐 때 씁니다. */
        template <typename TState>
        [[nodiscard]] static bool readFrom( const Archive& written, TState& outState )
        {
            Archive reading( written.getData(), written.getSize() );
            return outState.readState( reading );
        }

        /**
         * @brief @p state 의 `writeState` 바이트에서 리플렉션 머리(타입 판 + 칸 배치 해시)만 @p outArchive 에 씁니다. 손으로 꾸민 상태 바이트의 앞머리입니다.
         * @details 머리를 손으로 짜면 머리가 달라 다른 이유로 거절되어 거짓 통과한다. 그래서 늘 정상 바이트에서 가져온다.
         */
        template <typename TState>
        static void appendHeader( Archive& outArchive, const TState& state )
        {
            Archive stateBytes;
            state.writeState( stateBytes );
            outArchive.writeBytes( stateBytes.getData(), StateIO::kReflectedHeaderBytes );
        }

        /** @brief 새 @p TState 의 리플렉션 머리만 씁니다. 머리는 형식에만 달려 있어 빈 객체로 충분합니다. */
        template <typename TState>
        static void appendHeader( Archive& outArchive )
        {
            appendHeader( outArchive, TState{} );
        }

        /** @brief @p state 의 `writeState` 바이트에서 리플렉션 머리를 뺀 칸만 @p outArchive 에 씁니다. 바깥 반사 구조체의 칸으로 실릴 때의 바이트입니다. */
        template <typename TState>
        static void appendBody( Archive& outArchive, const TState& state )
        {
            Archive stateBytes;
            state.writeState( stateBytes );
            outArchive.writeBytes( stateBytes.getData() + StateIO::kReflectedHeaderBytes, stateBytes.getSize() - StateIO::kReflectedHeaderBytes );
        }

        /** @brief 두 상태의 바이트가 같으면 true 입니다. 같은 입력이 같은 판을 내는지 볼 때 씁니다. */
        template <typename TState>
        [[nodiscard]] static bool hasSameState( const TState& lhs, const TState& rhs )
        {
            Archive lhsBytes;
            lhs.writeState( lhsBytes );
            Archive rhsBytes;
            rhs.writeState( rhsBytes );
            return isSame( lhsBytes, rhsBytes );
        }

        /**
         * @brief 키트 규칙의 결정성을 봅니다. 규칙 객체에는 계약을 더하지 않고 초기화와 걸음 람다만 받습니다.
         * @details 다음 셋이 모두 맞으면 true 입니다.
         *          1. 새 상태 둘에 같은 걸음을 @p stepCount 번 돌린 바이트가 같다(난수 · 순서 의존이 없다).
         *          2. @p stepCount / 2 걸음 뒤 저장 → 새로 초기화한 상태로 읽기가 왕복한다(`roundTrips`).
         *          3. 읽은 쪽과 저장한 쪽이 남은 걸음을 이어 돈 바이트가 1 의 바이트와 같다(저장 밖에 숨은 상태가 없다).
         *          상태는 힙에 잡는다 — 월드형 규칙은 스택에 셋을 두기에 크다.
         * @param setup `bool( TState& )` — 같은 카탈로그 · 시드로 초기화합니다. false 면 실패입니다.
         * @param step  `void( TState&, int32 stepIndex )` — 한 걸음(입력 + 갱신)입니다. 입력은 걸음 번호로만 정합니다.
         */
        template <typename TState, typename TSetup, typename TStep>
        [[nodiscard]] static bool isDeterministic( TSetup&& setup, TStep&& step, int32 stepCount )
        {
            unique_ptr<TState> pFirst    = make_unique<TState>();
            unique_ptr<TState> pSecond   = make_unique<TState>();
            unique_ptr<TState> pSaved    = make_unique<TState>();
            unique_ptr<TState> pRestored = make_unique<TState>();
            const bool         bAllSetUp = setup( *pFirst ) && setup( *pSecond ) && setup( *pSaved ) && setup( *pRestored );
            if ( bAllSetUp == false )
                return false;
            return isDeterministicOn( *pFirst, *pSecond, *pSaved, *pRestored, step, stepCount );
        }

        /**
         * @brief `isDeterministic` 의 만들기 판입니다. 기본 생성자가 없는 형식(카탈로그를 빌려야 서는 상태)은 @p make 가 돌려주는 `optional<TState>` 로 넷을 만들고 판정은 같습니다.
         * @param make `optional<TState>()` — 같은 카탈로그 · 시드로 새 상태 하나를 만듭니다. 비어 있으면 실패입니다.
         */
        template <typename TState, typename TMake, typename TStep>
        [[nodiscard]] static bool isDeterministicMade( TMake&& make, TStep&& step, int32 stepCount )
        {
            optional<TState> first    = make();
            optional<TState> second   = make();
            optional<TState> saved    = make();
            optional<TState> restored = make();
            const bool       bAllMade = first.has_value() && second.has_value() && saved.has_value() && restored.has_value();
            if ( bAllMade == false )
                return false;
            return isDeterministicOn( *first, *second, *saved, *restored, step, stepCount );
        }

    private:
        /** @brief `isDeterministic` 의 판정 몸통입니다. 넷은 같은 입력으로 지어 둔 새 상태입니다. */
        template <typename TState, typename TStep>
        [[nodiscard]] static bool isDeterministicOn( TState& first, TState& second, TState& saved, TState& restored, TStep&& step, int32 stepCount )
        {
            const int32 savedStep = stepCount / 2;
            for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
            {
                step( first, stepIndex );
                step( second, stepIndex );
            }
            if ( hasSameState( first, second ) == false )
                return false;

            for ( int32 stepIndex = 0; stepIndex < savedStep; ++stepIndex )
            {
                step( saved, stepIndex );
            }
            if ( roundTrips( saved, restored ) == false )
                return false;
            for ( int32 stepIndex = savedStep; stepIndex < stepCount; ++stepIndex )
            {
                step( saved, stepIndex );
                step( restored, stepIndex );
            }
            return hasSameState( saved, restored ) && hasSameState( restored, first );
        }
    };
} // namespace sw
