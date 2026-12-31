#include "pch.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/TextCursor.h"

#include "Engine/Gameplay/Behavior/ConditionRegistry.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief 식 파서입니다. 읽으면서 후위 배열을 짓고, 틀리면 `_error` 에 첫 까닭을 적습니다. */
        struct ConditionExprInternal
        {
            static constexpr float64 kMaxLiteral = 100000000.0;

            TextCursor                          _cursor{};
            const ConditionNameResolver*        _pNames{ nullptr };
            vector<ConditionExpr::Instruction>* _pListInstruction{ nullptr }; ///< 짓는 식의 명령 배열
            vector<RegisteredParams>*           _pListArgument{ nullptr };    ///< 짓는 식의 호출 인자
            string                              _error{};
            uint32                              _registryGeneration{ 0 }; ///< 조건을 찾기 전에 읽은 등록표의 빠짐 세대
            uint32                              _depth{ 0 };

            static bool isNameChar( utf8 value )
            {
                return CharUtil::isIdentifierChar( value ) || CharUtil::isAnyOf( value, ".:" );
            }

            bool hasError() const { return _error.empty() == false; }

            void fail( string_view reason )
            {
                if ( hasError() == false )
                    _error = _cursor.formatError( reason );
            }

            // 낱말 사이의 공백은 문법이 아무 데나 받는다
            bool tryConsumeEnd()
            {
                _cursor.skipSpace();
                return _cursor.isAtEnd();
            }

            bool consume( string_view token )
            {
                _cursor.skipSpace();
                return _cursor.consume( token );
            }

            void emit( ConditionOpCode opCode ) const
            {
                ConditionExpr::Instruction instruction;
                instruction._opCode = opCode;
                _pListInstruction->push_back( instruction );
            }

            void emitNumber( float64 number ) const
            {
                ConditionExpr::Instruction instruction;
                instruction._opCode = ConditionOpCode::PushNumber;
                instruction._number = number;
                _pListInstruction->push_back( instruction );
            }

            /** @brief 등록 줄 @p entry 를 부르는 명령을 더합니다. 인자는 지금 읽어 들고 있습니다. */
            void emitCall( const ConditionEntry& entry, const vector<string_view>& listToken )
            {
                InstancedStruct      args( *entry._pArgsOps );
                const expected<void> read = InstancedStructText::read( args.getInstance(), *args.getType(), listToken );
                if ( read.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "'%#': %#", entry._pName, read.error() );
                    fail( textBuilder.view() );
                    return;
                }
                if ( rejectUnreadableFlag( args ) )
                    return;
                ConditionExpr::Instruction instruction;
                instruction._opCode    = ConditionOpCode::Call;
                instruction._function  = entry._function;
                instruction._callIndex = static_cast<uint32>( _pListArgument->size() ); // 호출마다 인자 하나를 쥐므로 쥔 수가 곧 글 순서다
                _pListArgument->push_back( RegisteredParams{ args.share(), &entry, _registryGeneration } );
                _pListInstruction->push_back( instruction );
            }

            /** @brief 인자 @p args 가 식을 평가하는 쪽이 답할 수 없는 플래그(`ConditionNameResolver::_flagAccess`)를 물으면 실패를 남기고 true 입니다. */
            bool rejectUnreadableFlag( const InstancedStruct& args )
            {
                static const hashed_string s_flagType( FlagName::kTypeName );
                if ( _pNames == nullptr || _pNames->_flagAccess == ConditionFlagAccess::EveryScope ) // 이름 표가 없는 `appendCall` 은 코드가 고른 조건만 부른다
                    return false;
                for ( const PropertyInfo& prop : args.getType()->getProperties() )
                {
                    if ( prop._typeName != s_flagType )
                        continue;
                    const FlagName            flag   = *prop.getValuePointer<FlagName>( args.getInstance() );
                    const optional<FlagScope> scope  = FlagRegistry::findScope( flag );
                    const bool                bWorld = scope.has_value() && *scope == FlagScope::World;
                    if ( bWorld && _pNames->_flagAccess == ConditionFlagAccess::World )
                        continue;
                    StringBuilder<constant::buffer::kMax512> textBuilder;
                    textBuilder.appendFormat( bWorld ? "플래그 '%#' 를 물을 수 없다 - 이 식을 평가하는 쪽은 플래그를 주지 않는다"
                                                     : "플래그 '%#' 는 파티 · 플레이어의 몫인데 이 식을 평가하는 쪽은 누구의 몫인지 모른다 - 선언의 scope 를 World 로 하거나 주체가 있는 조건에 쓴다",
                                              flag.getString() );
                    fail( textBuilder.view() );
                    return true;
                }
                return false;
            }

            /** @brief 호출 `이름( … )` 의 인자를 읽어 명령을 더합니다. 여는 괄호는 이미 넘겼습니다. */
            void readCall( string_view name )
            {
                const string_view rest          = _cursor.getRest();
                const size_t      closePosition = rest.find( ')' );
                if ( closePosition == string_view::npos )
                {
                    fail( "a call has no closing parenthesis" );
                    return;
                }
                const string_view argumentText = rest.substr( 0, closePosition );
                if ( argumentText.find( '(' ) != string_view::npos )
                {
                    fail( "call arguments cannot nest" );
                    return;
                }
                _cursor.advance( closePosition + 1 );
                const ConditionEntry* pEntry = ConditionRegistry::find( name );
                if ( pEntry == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "unknown condition '%#'", name );
                    fail( textBuilder.view() );
                    return;
                }
                if ( rejectForeignCall( name ) )
                    return;
                // 인자 대조는 칸 형식이 한다(`flag` 의 `FlagName` · `tag` 의 `TagID` 는 선언 표에 없는 이름을 거절한다). 이름 표는 그냥 이름만 본다.
                emitCall( *pEntry, InstancedStructText::splitList( argumentText, ',' ) );
            }

            /** @brief 이름 표가 조건 하나만 받는데(`ConditionNameResolver::only`) @p name 이 다른 조건이면 실패를 남기고 true 입니다. */
            bool rejectForeignCall( string_view name )
            {
                const ConditionNameResolver& names = *_pNames;
                if ( names._bOnlyCondition == false || name == string_view( names._pCondition ) )
                    return false;
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "'%#' cannot be called here (this expression only asks '%#')", name, names._pCondition );
                fail( textBuilder.view() );
                return true;
            }

            /** @brief 그냥 이름입니다. 인자 없는 등록 이름이면 그 조건이고, 아니면 이름 표가 정한 조건에 이름을 넘깁니다. 표에 없으면 오류입니다. */
            void readBareName( string_view name )
            {
                // `only` 식에서는 인자 없는 등록 이름도 그 조건의 인자다(태그 값이 게임 조건 이름과 같아도 게임 조건을 부르지 않는다)
                const ConditionEntry* pEntry      = _pNames->_bOnlyCondition ? nullptr : ConditionRegistry::find( name );
                const bool            bNoArgument = pEntry != nullptr && pEntry->_pArgsOps->_pfnGetType()->getProperties().empty();
                if ( bNoArgument )
                {
                    emitCall( *pEntry, {} );
                    return;
                }
                const ConditionNameResolver& names     = *_pNames;
                const bool                   bDeclared = names._pCondition != nullptr && ( names._pfnIsDeclared == nullptr || names._pfnIsDeclared( name ) );
                const ConditionEntry*        pBare     = bDeclared ? ConditionRegistry::find( names._pCondition ) : nullptr;
                if ( pBare == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "unknown name '%#' (not a registered condition without arguments, and not declared for this expression)", name );
                    fail( textBuilder.view() );
                    return;
                }
                const vector<string_view> listToken{ name };
                emitCall( *pBare, listToken );
            }

            void parseOperand()
            {
                _cursor.skipSpace();
                const size_t start     = _cursor.getPosition();
                const bool   bNegative = _cursor.consume( '-' );
                if ( CharUtil::isDigit( _cursor.peek() ) )
                {
                    float64 value = 0.0;
                    if ( _cursor.readNumber( value ) == false || value > kMaxLiteral )
                        fail( "a number is too large" );
                    else if ( isNameChar( _cursor.peek() ) ) // `3a` · `1.2.3`
                        fail( "a number has a stray letter" );
                    else
                        emitNumber( bNegative ? -value : value );
                    return;
                }
                const string_view token = _cursor.readWhile( isNameChar );
                if ( token.empty() )
                {
                    _cursor.setPosition( start );
                    fail( "an operand is missing" );
                    return;
                }
                if ( bNegative )
                {
                    fail( "'-' needs a number" );
                    return;
                }
                if ( consume( "(" ) )
                    readCall( token );
                else
                    readBareName( token );
            }

            /** @brief 비교 연산자를 읽습니다. 긴 것부터 봅니다. 없으면 false 입니다. */
            bool consumeCompare( CompareOp& outOp )
            {
                if ( consume( ">=" ) )
                    outOp = CompareOp::GreaterEqual;
                else if ( consume( "<=" ) )
                    outOp = CompareOp::LessEqual;
                else if ( consume( "==" ) )
                    outOp = CompareOp::Equal;
                else if ( consume( "!=" ) )
                    outOp = CompareOp::NotEqual;
                else if ( consume( ">" ) )
                    outOp = CompareOp::Greater;
                else if ( consume( "<" ) )
                    outOp = CompareOp::Less;
                else
                    return false;
                return true;
            }

            /** @brief 괄호 하나 또는 피연산자 하나입니다. 괄호 안은 식 전체(`||` 부터)입니다. */
            void parsePrimary()
            {
                if ( consume( "(" ) )
                {
                    parseOr(); // 깊이는 안쪽 `parseUnary` 가 센다(여기서도 세면 괄호 하나가 두 단이다)
                    if ( hasError() == false && consume( ")" ) == false )
                        fail( "a parenthesis is not closed" );
                    return;
                }
                parseOperand();
            }

            void parseTerm()
            {
                parsePrimary();
                while ( hasError() == false )
                {
                    if ( consume( "*" ) )
                    {
                        parsePrimary();
                        emit( ConditionOpCode::Multiply );
                    }
                    else if ( consume( "/" ) )
                    {
                        parsePrimary();
                        emit( ConditionOpCode::Divide );
                    }
                    else
                    {
                        return;
                    }
                }
            }

            void parseAdditive()
            {
                parseTerm();
                while ( hasError() == false )
                {
                    if ( consume( "+" ) )
                    {
                        parseTerm();
                        emit( ConditionOpCode::Add );
                    }
                    else if ( consume( "-" ) )
                    {
                        parseTerm();
                        emit( ConditionOpCode::Subtract );
                    }
                    else
                    {
                        return;
                    }
                }
            }

            void parseComparison()
            {
                parseAdditive();
                CompareOp op{ CompareOp::Equal };
                if ( hasError() == false && consumeCompare( op ) )
                {
                    parseAdditive();
                    emit( ConditionOpCode::Compare );
                    _pListInstruction->back()._compare = op;
                }
            }

            void parseUnary()
            {
                if ( ++_depth > ConditionExpr::kDepthLimits._maxDepth )
                {
                    fail( "the expression nests too deep" );
                    return;
                }
                _cursor.skipSpace();
                const bool bNot = _cursor.peek() == '!' && _cursor.peek( 1 ) != '=';
                if ( bNot )
                {
                    _cursor.advance();
                    parseUnary();
                    emit( ConditionOpCode::Not );
                }
                else
                {
                    parseComparison(); // 괄호는 피연산자 자리(`parsePrimary`)에서 읽는다 — `(a || b) && c` 도 `20 * (1 - x)` 도 같은 길이다
                }
                --_depth;
            }

            void parseAnd()
            {
                parseUnary();
                while ( hasError() == false && consume( "&&" ) )
                {
                    parseUnary();
                    emit( ConditionOpCode::And );
                }
            }

            void parseOr()
            {
                parseAnd();
                while ( hasError() == false && consume( "||" ) )
                {
                    parseAnd();
                    emit( ConditionOpCode::Or );
                }
            }

            /** @brief 평가에 필요한 스택 깊이를 잽니다. */
            static bool canFitStack( const vector<ConditionExpr::Instruction>& listInstruction )
            {
                int32 depth = 0;
                for ( const ConditionExpr::Instruction& instruction : listInstruction )
                {
                    const bool bPush = instruction._opCode == ConditionOpCode::PushNumber || instruction._opCode == ConditionOpCode::Call;
                    const bool bNot  = instruction._opCode == ConditionOpCode::Not;
                    if ( bPush )
                        ++depth;
                    else if ( bNot == false )
                        --depth; // 이항 연산은 둘을 꺼내 하나를 넣는다
                    if ( depth > ConditionExpr::kMaxStack )
                        return false;
                }
                return true;
            }

            static bool isTrue( float64 value )
            {
                return value != 0.0 && MathUtil::isNan( value ) == false;
            }

            static float64 toNumber( bool bValue )
            {
                return bValue ? 1.0 : 0.0;
            }
        };
    } // namespace

    SW_DEFINE_REGISTRY( ConditionEntry::getEntries, LockedRegistrationList<const ConditionEntry>, RegistrationOrder::Insertion )

    ConditionExpr::ConditionExpr()
        : _listInstruction{}
        , _listArgument{}
        , _text{}
        , _registryGeneration{ 0 }
    {
    }

    bool ConditionExpr::isEveryCallRegistered() const
    {
        const uint32 generation = ConditionRegistry::getRemovalGeneration(); // 훑기 전에 읽는다 — 훑는 사이 빠지면 다음 평가가 본다
        if ( _registryGeneration.load( std::memory_order_relaxed ) == generation )
            return true;
        for ( const RegisteredParams& args : _listArgument )
        {
            if ( args.isEntryRegistered() == false )
                return false;
        }
        _registryGeneration.store( generation, std::memory_order_relaxed );
        return true;
    }

    expected<void> ConditionExpr::tryCompile( string_view text, ConditionExpr& outExpr, const ConditionNameResolver& names )
    {
        outExpr = ConditionExpr{};
        ConditionExpr built;
        built._registryGeneration.store( ConditionRegistry::getRemovalGeneration() ); // 찾기 전에 읽는다 — 사이에 빠지면 다음 평가가 본다
        ConditionExprInternal parser;
        parser._cursor             = TextCursor{ text };
        parser._pNames             = &names;
        parser._pListInstruction   = &built._listInstruction;
        parser._pListArgument      = &built._listArgument;
        parser._registryGeneration = built._registryGeneration.load();
        if ( parser.tryConsumeEnd() )
            return {}; // 조건 없음
        parser.parseOr();
        if ( parser.hasError() == false && parser.tryConsumeEnd() == false )
            parser.fail( "unexpected text after the expression" );
        if ( parser.hasError() == false && ConditionExprInternal::canFitStack( built._listInstruction ) == false )
            parser.fail( "the expression is too large" );
        if ( parser.hasError() )
            return unexpected( Error{ Error::Type::InvalidArgument, "invalid condition expression", parser._error } );
        built._text = string( text );
        outExpr     = std::move( built );
        return {};
    }

    bool ConditionExpr::compile( string_view text, string_view sourceName, ConditionExpr& outExpr, const ConditionNameResolver& names )
    {
        const expected<void> compiled = tryCompile( text, outExpr, names );
        if ( compiled.has_value() )
            return true;
        SW_LOG_ERROR_ID( "ConditionExpr.Invalid", "%#: invalid condition '%#': %#", sourceName, text, compiled.error().detail() );
        return false;
    }

    float64 ConditionExpr::evaluateNumber( const GameplayContext& context ) const
    {
        using Internal = ConditionExprInternal;
        if ( _listInstruction.empty() )
            return 1.0;
        if ( isEveryCallRegistered() == false )
        {
            SW_LOG_ERROR_ID( "ConditionExpr.Stale", "Condition '%#' was compiled before a module it calls was unloaded - compile it again after a hot reload", _text.c_str() );
            return 0.0;
        }
        // 명령열은 파서가 만들어 연산마다 피연산자가 먼저 쌓이고 깊이는 `canFitStack` 이 봤다. 분석기는 그 불변을 몰라 빈 칸 읽기를 보므로 칸을 0 으로 시작한다.
        float64 arrStack[kMaxStack]{};
        int32   top = 0;
        // NOLINTBEGIN(clang-analyzer-security.ArrayBound): 같은 불변이다. 명령열을 짓는 셋(`tryCompile` · `appendCompare` · `appendCall`)이 연산 앞에 피연산자를 쌓아 스택 밑을 읽는 명령열은 생기지 않는다
        for ( const Instruction& instruction : _listInstruction )
        {
            switch ( instruction._opCode )
            {
                case ConditionOpCode::PushNumber:
                {
                    arrStack[top++] = instruction._number;
                    break;
                }
                case ConditionOpCode::Call:
                {
                    // 첫 호출은 문맥 그대로, 그다음은 자리 번호를 섞은 씨앗이다 — 한 식의 확률 호출이 한 굴림을 나누지 않는다.
                    const void* const pArgs = _listArgument[instruction._callIndex].get();
                    if ( instruction._callIndex == 0 )
                    {
                        arrStack[top++] = instruction._function( context, pArgs );
                    }
                    else
                    {
                        GameplayContext callContext = context;
                        callContext.mixCallSeed( instruction._callIndex );
                        arrStack[top++] = instruction._function( callContext, pArgs );
                    }
                    break;
                }
                case ConditionOpCode::Not:
                {
                    arrStack[top - 1] = Internal::toNumber( Internal::isTrue( arrStack[top - 1] ) == false );
                    break;
                }
                case ConditionOpCode::And:
                {
                    --top;
                    arrStack[top - 1] = Internal::toNumber( Internal::isTrue( arrStack[top - 1] ) && Internal::isTrue( arrStack[top] ) );
                    break;
                }
                case ConditionOpCode::Or:
                {
                    --top;
                    arrStack[top - 1] = Internal::toNumber( Internal::isTrue( arrStack[top - 1] ) || Internal::isTrue( arrStack[top] ) );
                    break;
                }
                case ConditionOpCode::Compare:
                {
                    --top;
                    arrStack[top - 1] = Internal::toNumber( CompareOpInfo::evaluate( instruction._compare, arrStack[top - 1], arrStack[top], kEqualTolerance ) );
                    break;
                }
                // 산술: 값이 없음(NaN)은 그대로 퍼지고, 0 으로 나누면 값이 없음이다.
                case ConditionOpCode::Add:
                {
                    --top;
                    arrStack[top - 1] += arrStack[top];
                    break;
                }
                case ConditionOpCode::Subtract:
                {
                    --top;
                    arrStack[top - 1] -= arrStack[top];
                    break;
                }
                case ConditionOpCode::Multiply:
                {
                    --top;
                    arrStack[top - 1] *= arrStack[top];
                    break;
                }
                case ConditionOpCode::Divide:
                {
                    --top;
                    arrStack[top - 1] = arrStack[top] == 0.0 ? std::nan( "" ) : arrStack[top - 1] / arrStack[top];
                    break;
                }
            }
        }
        return arrStack[top - 1];
        // NOLINTEND(clang-analyzer-security.ArrayBound)
    }

    bool ConditionExpr::evaluate( const GameplayContext& context ) const
    {
        return ConditionExprInternal::isTrue( evaluateNumber( context ) );
    }

    void ConditionExpr::appendCompare( CompareOp op, float64 number )
    {
        // 빈 식은 스택에 값이 없다. 평가가 빈 식에 주는 값(1)을 먼저 올려야 비교가 스택 밑을 읽지 않는다.
        Instruction push;
        push._opCode = ConditionOpCode::PushNumber;
        if ( _listInstruction.empty() )
        {
            push._number = 1.0;
            _listInstruction.push_back( push );
        }
        push._number = number;
        _listInstruction.push_back( push );
        Instruction compare;
        compare._opCode  = ConditionOpCode::Compare;
        compare._compare = op;
        _listInstruction.push_back( compare );
    }

    expected<void> ConditionExpr::appendCall( string_view name, const vector<string_view>& listArgument, bool bNegate )
    {
        const bool bFirst = _listInstruction.empty();
        if ( bFirst )
            _registryGeneration.store( ConditionRegistry::getRemovalGeneration() ); // `tryCompile` 과 같이 찾기 전에 읽는다
        const ConditionEntry* pEntry = ConditionRegistry::find( name );
        if ( pEntry == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "unknown condition", name } );
        ConditionExprInternal builder;
        builder._pListInstruction   = &_listInstruction;
        builder._pListArgument      = &_listArgument;
        builder._registryGeneration = _registryGeneration.load();
        builder.emitCall( *pEntry, listArgument );
        if ( builder.hasError() )
            return unexpected( Error{ Error::Type::InvalidArgument, "invalid condition arguments", builder._error } );
        if ( bNegate )
            builder.emit( ConditionOpCode::Not );
        if ( bFirst == false )
            builder.emit( ConditionOpCode::And );

        // 글은 오류 문장 · 추적에만 쓰고 다시 읽지 않는다.
        _text += bFirst ? "" : " && ";
        _text += bNegate ? "!" : "";
        _text += name;
        _text += '(';
        for ( size_t index = 0; index < listArgument.size(); ++index )
        {
            _text += index == 0 ? "" : ", ";
            _text += listArgument[index];
        }
        _text += ')';
        return {};
    }
} // namespace sw
