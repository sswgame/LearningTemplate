/**
 * @file EditSnapshotHistory.h
 * @brief 편집 모델의 스냅샷 되돌리기입니다 — 편집 직전 상태를 명령 스택(`CommandStack`)의 명령 하나로 올리고, 끄는 구간(슬라이더 끌기)의 편집은 한 명령으로 올립니다.
 * @details 예전에는 모델마다 자기 되돌리기 · 다시 하기 벡터를 들어 Ctrl+Z · History 창 · 바이트 한도 · 열린 상호작용 거절이 닿지 않았다(명령 이력 네 벌).
 *          지금 기록은 만들 때 받은 `CommandStack`(문서 패널의 스택)이다. 모델은 지금 상태를 만들고(`capture`) 넣는(`apply`) 법만 준다.
 *          명령은 편집 전 값만 들고, 처음 되돌릴 때 그때의 상태를 다시 하기 값으로 잡는다 — 스택 차례상 그때가 편집 직후 상태다.
 *          언리얼 트랜잭션 버퍼 · 유니티 Undo 는 프로세스에 하나, Godot `EditorUndoRedoManager` 는 문서(씬 · 리소스)마다 history 를 둔다 — 문서 스택에 묶는 Godot 쪽을 따른다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/EditorExports.h"
#include "Editor/Common/Workspace/Undo/UndoRecorder.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw::editor
{
    /**
     * @struct EditSnapshotBytes
     * @brief 되돌리기 단계의 스냅샷 값이 쥔 바이트입니다(되돌리기 바이트 한도가 센다). 셀 수 없는 형식은 컴파일이 거절한다.
     * @details 글은 길이, 수 · 열거는 크기, 반사 타입은 바이너리 직렬화 크기, 시퀀스는 원소 합이다. 그 밖의 스냅샷은 모델이 자기 직렬화로 센다(`EditSnapshotHistory::bindMeasured`).
     *          `sizeof` 로 세면 벡터 · 맵을 든 스냅샷이 24 바이트로 세어져 큰 문서의 단계가 한도에 닿지 않는다. 런타임 형식에는 에디터 셈을 두지 않는다.
     */
    struct SW_EDITOR_API EditSnapshotBytes
    {
        /** @brief 반사 타입 @p type 의 값 @p pInstance 의 바이너리 직렬화 크기입니다. 직렬화가 실패하면 그 오류를 남기고 0 입니다. */
        static uint64 measureReflected( const TypeInfo& type, const void* pInstance );

        /** @brief @p T 를 이 형식이 셀 수 있으면 true 입니다. */
        template <typename T>
        static constexpr bool isMeasurable()
        {
            constexpr bool bPlainValue = std::is_same_v<T, string> || std::is_arithmetic_v<T> || std::is_enum_v<T>;
            if constexpr ( bPlainValue || HasStaticType_v<T> )
                return true;
            else if constexpr ( IsRange<T>::value )
                return isMeasurable<typename T::value_type>();
            else
                return false;
        }

        template <typename T>
        static uint64 measure( const T& value )
        {
            if constexpr ( std::is_same_v<T, string> )
            {
                return static_cast<uint64>( value.size() );
            }
            else if constexpr ( std::is_arithmetic_v<T> || std::is_enum_v<T> )
            {
                return static_cast<uint64>( sizeof( T ) );
            }
            else if constexpr ( HasStaticType_v<T> )
            {
                return measureReflected( *T::StaticType(), &value );
            }
            else if constexpr ( IsRange<T>::value )
            {
                uint64 bytes = 0;
                for ( const auto& element : value )
                {
                    bytes += measure( element );
                }
                return bytes;
            }
            else
            {
                static_assert( sizeof( T ) == 0, "a snapshot type must be a string, a number, a reflected type or a sequence of those - bind others with bindMeasured" );
                return 0;
            }
        }

    private:
        template <typename T, typename = void>
        struct IsRange : std::false_type
        {
        };
        template <typename T>
        struct IsRange<T, std::void_t<typename T::value_type, decltype( std::declval<const T&>().begin() ), decltype( std::declval<const T&>().end() )>> : std::true_type
        {
        };
    };

    /**
     * @class EditSnapshotHistory
     * @brief 스냅샷 값 @p TSnapshot 의 되돌리기입니다. 쓰기 전에 `bind` 로 상태를 만들고 넣는 법을 준다(필수 — 없으면 단언).
     */
    template <typename TSnapshot>
    class EditSnapshotHistory
    {
    public:
        using CaptureDelegate     = Delegate<TSnapshot()>;
        using ApplyDelegate       = Delegate<bool( const TSnapshot& )>;
        using InteractionDelegate = UndoRecorder::InteractionDelegate;
        using MeasureDelegate     = Delegate<uint64( const TSnapshot& )>;

        /** @brief 명령을 @p stack(문서 패널의 스택)에 올립니다. 스택은 이 기록보다 오래 산다. */
        explicit EditSnapshotHistory( CommandStack& stack )
            : _recorder{ stack }
            , _capture{}
            , _apply{}
            , _measure{}
            , _pendingBefore{}
        {
        }
        EditSnapshotHistory( const EditSnapshotHistory& )            = delete;
        EditSnapshotHistory& operator=( const EditSnapshotHistory& ) = delete;

        /**
         * @brief 지금 상태를 만드는 법(@p capture)과 되돌린 상태를 넣는 법(@p apply — 넣은 뒤 모델이 할 일까지)입니다. 모델의 생성자에서 한 번 겁니다.
         * @details @p apply 는 넣었으면 true 다. 글 스냅샷을 읽지 못하면 상태를 그대로 두고 false 를 돌려준다 — 스택이 위치를 옮기지 않는다(`CommandStack::undo`).
         * @param readInteraction 편집 창구(`getEditRecorder`)가 끄는 구간을 쥘지 정할 때 읽습니다(`UndoRecorder::bindEdit`). 묶지 않으면 편집마다 한 단계다.
         */
        void bind( CaptureDelegate capture, ApplyDelegate apply, InteractionDelegate readInteraction = {} )
        {
            static_assert( EditSnapshotBytes::isMeasurable<TSnapshot>(), "EditSnapshotBytes cannot measure this snapshot type - use bindMeasured" );
            bindHistory( std::move( capture ), std::move( apply ), std::move( readInteraction ) );
        }
        /**
         * @brief `EditSnapshotBytes` 가 셀 수 없는 스냅샷(반사가 아닌 런타임 형식)의 `bind` 입니다. @p measure 는 스냅샷 하나의 바이트이며, 모델이 자기 파일 직렬화의 크기로 센다.
         * @details 셈을 런타임 형식에 두면 에디터만 쓰는 손 셈이 게임 헤더에 남는다. 직렬화는 모델이 이미 가진 길이라 빠진 칸이 없다.
         */
        void bindMeasured( CaptureDelegate capture, ApplyDelegate apply, MeasureDelegate measure, InteractionDelegate readInteraction = {} )
        {
            static_assert( EditSnapshotBytes::isMeasurable<TSnapshot>() == false, "EditSnapshotBytes measures this snapshot type - use bind" );
            _measure = std::move( measure );
            bindHistory( std::move( capture ), std::move( apply ), std::move( readInteraction ) );
        }
        /** @brief 명령이 올라가는 스택입니다. 창이 Ctrl+Z 를 이리 보낸다(`EditorPanel::findPanelCommandStack`). */
        CommandStack& getStack() const { return _recorder.getStack(); }
        /** @brief Model 의 편집 함수가 쓰는 창구입니다(`UndoRecorder::getEditRecorder` — `edit` 이 mutate 앞에서 전 값을 잡는다). */
        const DocumentEditRecorder& getEditRecorder() const { return _recorder.getEditRecorder(); }
        /** @brief 쥔 끄는 구간이 있고 위젯 · 기즈모를 놓았으면 한 단계로 올립니다. 패널이 그리기마다 부른다. */
        void flush() { _recorder.flush(); }
        /** @brief 끄는 구간을 쥐고 있으면 true 입니다. */
        [[nodiscard]] bool isHolding() const { return _recorder.isHolding(); }

        /** @brief 이 기록의 명령을 모두 지웁니다(문서를 새로 읽을 때). */
        void clear() { _recorder.clear(); }

        /** @brief 방금 올린 편집을 되돌리고 다시 하기에서도 지웁니다. 편집을 거절해 없던 일로 할 때 씁니다(되돌리기 · 다시 하기는 `getStack` 에만 있다). */
        void cancelLast() { _recorder.cancelLast(); }

        /** @brief 이 기록의 편집 단계 번호입니다(`UndoRecorder::getEditStep` — 저장 지점은 스택이 아니라 기록마다 둔다). */
        uint64 getEditStep() const { return _recorder.getEditStep(); }
        void   markSaved() { _recorder.markSaved(); }
        void   markSavedAt( uint64 editStep ) { _recorder.markSavedAt( editStep ); }
        void   markUnsaved() { _recorder.markUnsaved(); }
        bool   isUnsaved() const { return _recorder.isUnsaved(); }

    private:
        void bindHistory( CaptureDelegate capture, ApplyDelegate apply, InteractionDelegate readInteraction )
        {
            _capture = std::move( capture );
            _apply   = std::move( apply );
            _recorder.bindEdit( SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
            { _pendingBefore = _capture(); } ),
                                SW_DELEGATE_LAMBDA( Delegate<void( string_view )>, [this]( string_view label )
            {
                pushStep( std::move( _pendingBefore ), label );
                _pendingBefore = TSnapshot{}; // 옮긴 뒤 상태는 형식마다 달라 빈 값으로 맞춘다
            } ),
                                std::move( readInteraction ) );
        }

        /** @brief 편집 직전 상태 @p before 를 명령으로 올립니다(창구가 부른다). 다시 하기 기록은 스택이 버린다. 전 값은 단계로 옮겨 단계마다 문서를 한 벌 더 복사하지 않는다. */
        void pushStep( TSnapshot&& before, string_view label )
        {
            SW_ASSERT( _capture.isBound() && _apply.isBound() );
            const uint64           bytes = measureBytes( before );
            const shared_ptr<Step> pStep = make_shared<Step>( Step{ std::move( before ), TSnapshot{}, false } );
            // 편집 단계 번호는 기록기가 적용한 뒤에 옮긴다(`UndoRecorder::push`)
            _recorder.push( label, SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
            {
                if ( pStep->_bHasAfter == false )
                {
                    pStep->_after     = _capture(); // 처음 되돌릴 때의 상태가 편집 직후다(스택 차례)
                    pStep->_bHasAfter = true;
                }
                return _apply( pStep->_before );
            } ),
                            SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
            { return _apply( pStep->_after ); } ),
                            bytes * 2 );
        }

        struct Step
        {
            TSnapshot _before;
            TSnapshot _after;
            bool      _bHasAfter; // NOLINT(sw-bool-flag): 집합체다(중괄호로 만든다)
        };

        /** @brief 단계가 쥔 바이트입니다(`EditSnapshotBytes`, 셀 수 없는 형식은 `bindMeasured` 로 받은 셈). */
        uint64 measureBytes( const TSnapshot& snapshot ) const
        {
            if constexpr ( EditSnapshotBytes::isMeasurable<TSnapshot>() )
                return EditSnapshotBytes::measure( snapshot );
            else
                return _measure( snapshot ); // `bind` 가 컴파일에서 거절하므로 `bindMeasured` 로만 묶였다
        }

    private:
        UndoRecorder    _recorder;
        CaptureDelegate _capture{};
        ApplyDelegate   _apply{};
        MeasureDelegate _measure{};
        TSnapshot       _pendingBefore; ///< 창구가 mutate 앞에서 잡은 전 값(쥔 구간이면 구간 첫 편집의 것)
    };
} // namespace sw::editor
