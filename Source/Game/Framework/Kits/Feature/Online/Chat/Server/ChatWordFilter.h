/**
 * @file ChatWordFilter.h
 * @brief 채팅 검열입니다. 글 정규화(`ChatTextNormalizer`), 금칙어 거르개(`ChatWordFilter`), 도배 방지기(`ChatSpamGuard`)가 같은 정규화를 씁니다.
 * @details 전각 ASCII(U+FF01~FF5E)를 반각으로, ASCII 대문자를 소문자로 바꾸는 것은 유니코드 규칙이라 코드에 있다. 건너뛸 글자(`b.a.d` 의 `.` · 0 폭 글자)는
 *          운영 정책이라 데이터다(`Config/Server/Online/ChatIgnoredCharacters.txt`, 한 줄에 `U+XXXX` 하나, `#` 은 주석).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ChatTextNormalizer
     * @brief 코드 포인트 하나의 정규화와 정규화한 글의 해시입니다. 만든 뒤에는 읽기만 한다.
     */
    class SW_KIT_SERVER_API ChatTextNormalizer
    {
    public:
        /** @brief 건너뛸 글자 파일을 읽습니다. 파일이 없거나 줄이 `U+XXXX` 가 아니면 오류를 남기고 false 이며 목록은 비어 있습니다. */
        [[nodiscard]] bool loadFromFile( const AbsolutePath& path );

        /** @brief 정규화한 글자 하나입니다. 건너뛸 글자이면 0 입니다. */
        uint32 normalize( uint32 codepoint ) const;
        /** @brief 정규화한 글의 64비트 해시(코드 포인트 단위 FNV-1a)입니다. 글자가 건너뛰어지거나 바뀌어도(대소문자 · 전각) 같은 값이 된다. */
        uint64 computeTextHash( string_view text ) const;

    private:
        /** @brief 건너뛸 글자를 바로 정합니다(테스트 · 도구). */
        void setIgnored( vector<uint32> listCodepoint );

    private:
        vector<uint32> _listIgnored; ///< 정렬해 둔다(이진 탐색)
    };

    // 금칙어 필터입니다. 아호-코라식 자동자(코드 포인트 단위)로 글을 한 번 훑어 걸린 구간을 가리거나 거절합니다.
    // 정규화는 `ChatTextNormalizer` 다(대소문자 · 전각, 건너뛸 글자는 데이터). 건너뛸 글자는 건너뛰고 맞추고, 가릴 때는 걸린 구간 안의 그 글자도 가린다
    // (`b.a.d` 는 `*****` 가 된다).
    // 낱말도 같은 정규화를 거쳐 넣는다. 만든 뒤에는 읽기만 하므로 여러 스레드가 `apply` 를 함께 불러도 된다.
    /** @brief 걸렸을 때 할 일입니다. */
    ENUM()
    enum class ChatFilterMode : uint8
    {
        Mask = 0, ///< 걸린 코드 포인트를 '*' 로 가린다
        Reject,   ///< 걸리면 글 전체를 거절한다
    };

    /** @brief 필터링 판정 결과입니다. */
    ENUM()
    enum class ChatFilterResult : uint8
    {
        Clean = 0,
        Masked,
        Rejected,
        InvalidText, ///< 잘못된 UTF-8 이다
    };

    /**
     * @class ChatWordFilter
     * @brief 금칙어 필터입니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API ChatWordFilter
    {
    public:
        REFLECT_BODY( DevReflect );
        ChatWordFilter();

        /**
         * @brief 텍스트 파일(한 줄에 낱말 하나, `#` 으로 시작하면 주석, UTF-8)을 읽어 `initialize` 합니다.
         * @return 파일을 읽지 못하거나 UTF-8 이 아닌 줄이 있으면 false 를 반환하고 낱말 0개(거르지 않음)로 둡니다. 운영 서버는 기동할 때 이것을 오류로 다룹니다.
         */
        [[nodiscard]] bool loadFromFile( const AbsolutePath& path, ChatFilterMode mode, const ChatTextNormalizer& normalizer );

        /** @brief @p text 를 거릅니다. Masked 이면 @p outText 가 가린 글이고, Clean 이면 원문 그대로이며, Rejected 나 InvalidText 이면 건드리지 않습니다. */
        ChatFilterResult apply( string_view text, string& outText ) const;

    private:
        /** @brief 자동자 노드입니다. 0번이 루트입니다. */
        struct Node
        {
            unordered_map<uint32, int32> _mapChild{};
            int32                        _fail{ 0 };
            int32                        _matchLength{ 0 }; ///< 여기서 끝나는 가장 긴 낱말의 길이이다. 정규화한 코드 포인트 수이며 실패 링크에서도 물려받는다
        };

        /** @brief @p nodeIndex 노드의 @p codepoint 자식 번호를 반환합니다. 없으면 비어 있습니다. */
        optional<int32> findChild( int32 nodeIndex, uint32 codepoint ) const;
        void            computeFailLinks();
        /** @brief 낱말 목록으로 자동자를 만들고 들어간 낱말 수를 반환합니다. 빈 낱말, 건너뛸 글자만 있는 낱말, 잘못된 UTF-8 낱말은 버립니다. 정규화는 @p normalizer 를 복사해 둔다. */
        FUNCTION( TestCallable )
        int32 initialize( const vector<string>& listWord, ChatFilterMode mode, const ChatTextNormalizer& normalizer );

    private:
        vector<Node>       _listNode;
        ChatTextNormalizer _normalizer;
        int32              _wordCount;
        ChatFilterMode     _mode;
    };

    // 도배를 막습니다. 보내는 속도는 서버 전체 창(`SharedWindowCounter`, 한도는 `ChatSpamConfig::getRateLimit`)으로 `ChatLogic` 이 세고, 같은 글 반복(정규화 해시가 창 안에서 상한에 닿음)은 이 방지기가 봅니다.
    // 반복 이력은 계정이 접속한 서버의 메모리에 둔다. 다른 서버로 다시 접속하면 비지만 반복 창이 짧고(초 단위) 다시 접속하려면 로그인 한도를 지나야 한다. 서비스 스레드 하나에서 쓴다.
    /**
     * @brief 도배 방지 설정입니다(채팅 키트 설정 `_spam`, 모든 칸 필수). 코드 기본값은 0 이라 채우지 않으면 `ChatLogic::initialize` 가 거절한다(감사 O-18 — 정책 값을 C++ 상수로 두지 않는다).
     */
    REFLECT()
    struct ChatSpamConfig
    {
        REFLECT_BODY();
        static constexpr int32 kMaxRepeatCount = 16; ///< 반복 상한의 상한이자 `ChatSpamGuard` 가 계정마다 기억하는 글 수. 상한이 이력보다 크면 반복이 끝내 안 잡힌다
        /** @brief 버킷 토큰 하나가 다시 차는 간격입니다. 서버 전체 창으로 옮겨 센다(`getRateLimit`). */
        PROPERTY( Required, Min = 1, Max = 3600000, Units = ms )
        Duration _refillInterval{};
        /** @brief 같은 글 반복을 세는 창입니다. */
        PROPERTY( Required, Min = 1, Max = 3600000, Units = ms )
        Duration _repeatSpan{};
        /** @brief 한꺼번에 보낼 수 있는 글 수(버킷 크기)입니다. 창 한도가 그 절반이라 2 이상이어야 한다. */
        PROPERTY( Required, Min = 2, Max = 1000 )
        int32 _burstCount{ 0 };
        /** @brief 창 안에서 같은 글을 이 횟수까지 허용한다. 그다음 글은 거절한다. */
        PROPERTY( Required, Min = 1, Max = kMaxRepeatCount )
        int32 _maxRepeatCount{ 0 };

        /** @brief 보내는 속도의 서버 전체 창입니다. 버킷 (`_burstCount`, `_refillInterval`) 보다 느슨하지 않게 옮긴다(`SharedWindowLimit::fromBucket`). */
        SharedWindowLimit getRateLimit() const { return SharedWindowLimit::fromBucket( _burstCount, _refillInterval ); }
        /** @brief 모든 칸이 채워졌는가(코드로 만든 설정이 빈 채로 서비스를 세우지 않게). */
        bool isComplete() const
        {
            const bool bRepeatOk = _repeatSpan > Duration::zero() && 1 <= _maxRepeatCount && _maxRepeatCount <= kMaxRepeatCount;
            return bRepeatOk && getRateLimit().isValid();
        }
    };

    /**
     * @class ChatSpamGuard
     * @brief 도배 방지기입니다.
     */
    class SW_KIT_SERVER_API ChatSpamGuard
    {
    public:
        ChatSpamGuard();

        /** @brief 설정과 정규화(반복 해시가 쓴다, 금칙어 거르개와 같은 것)를 받습니다. 정규화는 복사해 둔다. */
        void initialize( const ChatSpamConfig& settings, const ChatTextNormalizer& normalizer );

        /**
         * @brief 같은 글 반복을 판정합니다. 반복이 아니면 반복 기록에 넣고 true, 반복이면 false 입니다(기다릴 시간은 반복 창 `_repeatSpan`).
         * @details 속도 셈보다 먼저 부른다. 속도로 거절될 글도 기록에 남아 반복을 더 일찍 잡는다.
         */
        [[nodiscard]] bool acceptRepeat( AccountID accountID, string_view text, UnixMilliseconds now );
        /** @brief 계정이 떠났을 때 반복 기록을 지웁니다. */
        void remove( AccountID accountID ) { _mapAccountToHistory.erase( accountID ); }

    private:
        /** @brief 보낸 글 하나의 해시와 시각입니다. */
        struct SentText
        {
            uint64           _hash{ 0 };
            UnixMilliseconds _time{};
        };

        /** @brief 계정 하나의 최근 글 링 버퍼입니다. 가득 차면 가장 오래된 글을 덮습니다. */
        using History = RingBuffer<SentText, static_cast<uint32>( ChatSpamConfig::kMaxRepeatCount )>;

        unordered_map<AccountID, History> _mapAccountToHistory;
        ChatSpamConfig                    _settings;
        ChatTextNormalizer                _normalizer;
    };
} // namespace sw
