/**
 * @file XMLElementReadResult.h
 * @brief 원소 표 읽기(`XMLElementRow` 표)의 결과입니다. 읽은 수와 틀린 원소 수를 함께 들고, 틀린 원소가 하나라도 있으면 실패로 판정합니다.
 * @details 수는 비공개다. 읽은 수만 골라 넘기면 틀린 행을 뺀 채 로드가 성공한다. 언리얼 `UDataTable` 가져오기 · 유니티 `ScriptableObject` 검증처럼 틀린 행이 있는 표는 받지 않는다.
 *          이 헤더에는 형식과 표 읽기 선언만 둔다. 카탈로그 헤더의 `loadRoot` 선언과 테스트의 `loadFromDetachedText` 는 형식의 정의를 봐야 하는데, 표 읽기 몸통은 XML 헤더를 끌어온다.
 *          몸통과 표 줄(`XMLElementRow`)은 `XMLElementRow.h` 에 있고, 표를 읽는 `.cpp` 는 그쪽을 include 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;
    struct XMLSourceText;
    template <typename TReader, typename TValueRead>
    struct XMLElementRow;

    /**
     * @class XMLElementReadResult
     * @brief 표 읽기의 결과입니다. 엔진 읽기는 `isClean`, 항목이 있어야 하는 카탈로그 루트 읽기는 `isLoaded` 로 판정하고, 문맥의 오류로 판정하는 읽기는 `relayTo` 로 넘깁니다.
     * @details 표로 적을 수 없는 손 읽기(원소 이름이 노드 종류인 재귀 트리)만 `makeCounted` 로 두 수를 함께 싣는다.
     */
    class [[nodiscard]] SW_API XMLElementReadResult
    {
    public:
        /** @brief 표를 읽기 전에 멈춘 읽기(루트 속성 · 필수 데이터가 틀림)의 결과입니다. 까닭은 부른 쪽이 문맥에 적는다. */
        [[nodiscard]] static constexpr XMLElementReadResult makeFailed() { return XMLElementReadResult{ 0, 1, 0 }; }
        /** @brief 표로 적을 수 없는 손 읽기의 결과입니다. 읽은 수만으로는 성공을 만들 수 없게 틀린 원소 수를 함께 받는다. */
        [[nodiscard]] static constexpr XMLElementReadResult makeCounted( uint32 loadedCount, uint32 failedCount ) { return XMLElementReadResult{ loadedCount, failedCount, 0 }; }

        /**
         * @brief 원소 @p parent 의 자식을 적힌 순서대로 읽습니다. 이름은 `XMLNode::isSameName` 으로 비교합니다.
         * @details 표에 없는 이름은 `Xml.UnknownElement`, `once` 줄을 두 번 적으면 `Xml.RepeatedElement` 이고 모두 실패로 셉니다.
         *          이름 오류는 @p source 로 그 원소의 `경로:줄:` 을 단다(원문이 없으면 경로만). 기본값이 없어 원문을 빠뜨리려면 `XMLSourceText{}` 를 적어야 한다.
         *          한 문맥에 여러 파일을 모으는 읽기(외형)는 경로와 그 파일 원문을 함께 넘긴다.
         */
        template <typename TReader, typename TValueRead, size_t Count>
        [[nodiscard]] static XMLElementReadResult readChildren( TReader& reader, const XMLNode& parent, ValidationContext& context, const XMLElementRow<TReader, TValueRead> ( &arrElement )[Count],
                                                                const XMLSourceText& source );
        /** @brief `readChildren` 의 표 순서 버전입니다. 파일 안의 순서와 상관없이 앞 줄을 먼저 다 읽는다(뒤 줄이 앞 줄의 결과를 찾아보는 정의). */
        template <typename TReader, typename TValueRead, size_t Count>
        [[nodiscard]] static XMLElementReadResult readChildrenInTableOrder( TReader& reader, const XMLNode& parent, ValidationContext& context,
                                                                            const XMLElementRow<TReader, TValueRead> ( &arrElement )[Count], const XMLSourceText& source );
        /**
         * @brief 원소 @p node 하나를 표에서 이름이 맞는 줄로 읽습니다. 부모 없이 받은 원소(문서 루트 이름으로 데이터 종류를 고르는 묶음)가 씁니다.
         * @details 표에 없는 이름은 `Xml.UnknownElement` 이고 실패로 셉니다. 줄은 @p source 로 단다(`readChildren` 과 같다).
         */
        template <typename TReader, typename TValueRead, size_t Count>
        [[nodiscard]] static XMLElementReadResult readElement( TReader& reader, const XMLNode& node, ValidationContext& context, const XMLElementRow<TReader, TValueRead> ( &arrElement )[Count],
                                                               const XMLSourceText& source );

        /** @brief 틀린 원소(읽지 못함 · 모르는 이름 · 되풀이 · 빠진 필수 원소)가 없습니다. */
        [[nodiscard]] constexpr bool isClean() const { return _failedCount == 0; }
        /** @brief 틀린 원소가 없고 세는 원소(`uncounted` 가 아닌 줄)를 하나 이상 읽었습니다. 항목이 있어야 하는 읽기(카탈로그 루트)가 쓴다. */
        [[nodiscard]] constexpr bool isLoaded() const { return isClean() && _loadedCount > 0; }
        /** @brief 읽기에 성공한 원소 중 세는 줄의 수입니다. 로그 · 테스트에만 쓴다. 성공 판정은 `isClean` · `isLoaded` 다. */
        [[nodiscard]] constexpr uint32 getLoadedCount() const { return _loadedCount; }
        /** @brief 틀린 원소 수입니다. 로그 · 테스트에만 쓴다. */
        [[nodiscard]] constexpr uint32 getFailedCount() const { return _failedCount; }
        /**
         * @brief 판정을 @p context 의 오류로 하는 읽기(한 문맥에 여러 원소 · 여러 파일의 오류를 모아 끝에서 한 번 판정한다)가 결과를 넘기고 끝냅니다. 결과를 `(void)` 로 버리지 않는다.
         * @details 틀린 원소의 까닭은 표와 줄 읽기가 이미 @p context 에 적었으므로 다시 적지 않는다. 틀린 원소가 있는데 이 읽기가 @p context 에 오류를 하나도 더하지 않았을 때만
         *          (줄 읽기가 까닭을 적지 않고 false 를 돌려줬다) `Xml.ElementReadFailed` 를 적어, 문맥만 보는 판정이 그 실패를 놓치지 않게 한다.
         *          읽기 앞의 오류 수와 견준다 — 여러 파일을 모으는 문맥에 앞 읽기의 오류가 있어도 이 읽기의 말없는 실패가 묻히지 않는다.
         */
        void relayTo( ValidationContext& context ) const;

    private:
        constexpr XMLElementReadResult( uint32 loadedCount, uint32 failedCount, int32 errorCountBefore )
            : _loadedCount{ loadedCount }
            , _failedCount{ failedCount }
            , _errorCountBefore{ errorCountBefore }
        {
        }

        /** @brief 표 읽기가 시작하는 빈 결과입니다. `relayTo` 가 견줄 @p context 의 지금 오류 수를 싣는다. */
        [[nodiscard]] static XMLElementReadResult makeStarted( const ValidationContext& context );

        /** @brief 표에 없는 이름의 원소, 두 번 적은 `once` 원소, 빠진 `required` 원소를 모두 알리고 그 수만큼 실패로 세어 시작합니다. */
        template <typename TReader, typename TValueRead, size_t Count>
        [[nodiscard]] static XMLElementReadResult validateNames( const XMLNode& parent, ValidationContext& context, const XMLElementRow<TReader, TValueRead> ( &arrElement )[Count],
                                                                 const XMLSourceText& source );
        template <typename TReader, typename TValueRead>
        static void addResult( XMLElementReadResult& inoutResult, const XMLElementRow<TReader, TValueRead>& element, bool bRead );
        /** @brief @p parent 아래 표에 없는 원소 @p node 를 @p context 에 오류로 적습니다(`Xml.UnknownElement`, 줄은 @p node 의 줄). */
        static void reportUnknown( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& node );
        /** @brief 부모 없이 받은 원소 @p node 가 표에 없다고 @p context 에 오류로 적습니다(`Xml.UnknownElement`). */
        static void reportUnknownRoot( ValidationContext& context, const XMLSourceText& source, const XMLNode& node );
        /**
         * @brief 한 번만 적는 줄에 맞는 원소 @p first · @p second 가 둘 다 있다고 @p second 의 줄로 @p context 에 오류로 적습니다(`Xml.RepeatedElement`). 둘째 것이 앞의 값을 말없이 덮지 않게 한다.
         * @details 받는 함수 줄(`accepting`)은 이름이 다른 두 원소가 맞을 수 있어 두 이름을 함께 적는다.
         */
        static void reportRepeated( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& first, const XMLNode& second );
        /** @brief 반드시 적는 줄의 원소 @p pName 이 @p parent 아래 없다고 @p parent 의 줄로 @p context 에 오류로 적습니다(`Xml.RequiredElementMissing`). */
        static void reportMissing( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const utf8* pName );

    private:
        uint32 _loadedCount;      ///< 읽기에 성공한 원소 중 세는 줄(`uncounted` 가 아닌 줄)의 수
        uint32 _failedCount;      ///< 읽지 못한 원소, 모르는 이름의 원소, 되풀이한 `once` 원소, 빠진 `required` 원소의 수
        int32  _errorCountBefore; ///< 읽기를 시작할 때 문맥에 있던 오류 수. 문맥 없이 만든 결과(`makeFailed` · `makeCounted`)는 0 이라 문맥에 오류가 하나도 없을 때만 `relayTo` 가 적는다
    };
} // namespace sw
