#include "pch.h"

#include "Programs/ReflectionParser/Parse/ParserContext.h"

#include "Core/Log/Logger.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"

namespace sw
{
    ParserContext::ParserContext( const ParserConfig& config )
        : _pConfig{ &config }
        , _index{ clang_createIndex( 0, 0 ) }
        , _translationUnit{ nullptr }
    {
    }

    ParserContext::~ParserContext()
    {
        if ( _translationUnit != nullptr )
        {
            clang_disposeTranslationUnit( _translationUnit );
            _translationUnit = nullptr;
        }
        if ( _index != nullptr )
        {
            clang_disposeIndex( _index );
            _index = nullptr;
        }
    }

    bool ParserContext::save( const string& path ) const
    {
        if ( _translationUnit == nullptr )
            return false;
        return clang_saveTranslationUnit( _translationUnit, path.c_str(), clang_defaultSaveOptions( _translationUnit ) ) == CXSaveError_None;
    }

    bool ParserContext::parse( const string& filePath, const vector<string>& listIncludePath, const vector<ParserUnsavedFile>& listUnsaved,
                               const bool bReportErrors, const vector<string>& listExtraArgument, const uint32 extraFlags )
    {
        if ( _index == nullptr )
        {
            SW_LOG_ERROR_ID( "ParserContext.FailedCreateCXIndex", "Failed to create CXIndex." );
            return false;
        }

        if ( _translationUnit != nullptr )
        {
            clang_disposeTranslationUnit( _translationUnit );
            _translationUnit = nullptr;
        }

        vector<string> listArgumentString = _pConfig->makeArgs( listIncludePath );
        listArgumentString.insert( listArgumentString.end(), listExtraArgument.begin(), listExtraArgument.end() );
        vector<const utf8*> listArgumentPointer;
        listArgumentPointer.reserve( listArgumentString.size() );
        for ( const string& argument : listArgumentString )
        {
            listArgumentPointer.push_back( argument.c_str() );
        }

        vector<CXUnsavedFile> listCxUnsaved;
        listCxUnsaved.reserve( listUnsaved.size() );
        for ( const ParserUnsavedFile& unsaved : listUnsaved )
        {
            CXUnsavedFile cxUnsaved{};
            cxUnsaved.Filename = unsaved._pPath->c_str();
            cxUnsaved.Contents = unsaved._pContent->c_str();
            cxUnsaved.Length   = static_cast<uint32>( unsaved._pContent->size() );
            listCxUnsaved.push_back( cxUnsaved );
        }

        // DetailedPreprocessingRecord 는 annotate 매크로 경로에 필요 없고 TU 비용만 크다
        constexpr uint32 kParseFlags = CXTranslationUnit_SkipFunctionBodies | CXTranslationUnit_Incomplete;
        _translationUnit             = clang_parseTranslationUnit(
            _index, filePath.c_str(), listArgumentPointer.data(), static_cast<int32>( listArgumentPointer.size() ),
            listCxUnsaved.empty() ? nullptr : listCxUnsaved.data(), static_cast<uint32>( listCxUnsaved.size() ), kParseFlags | extraFlags );

        if ( _translationUnit == nullptr )
        {
            SW_LOG_ERROR_ID( "ParserContext.ClangParseTranslationUnitFailed", "clang_parseTranslationUnit failed for: %#", filePath );
            return false;
        }

        bool         bHasError       = false;
        const uint32 diagnosticCount = clang_getNumDiagnostics( _translationUnit );
        for ( uint32 diagnosticIndex = 0; diagnosticIndex < diagnosticCount; ++diagnosticIndex )
        {
            const CXDiagnostic diagnostic = clang_getDiagnostic( _translationUnit, diagnosticIndex );
            if ( clang_getDiagnosticSeverity( diagnostic ) >= CXDiagnostic_Error )
            {
                const CXString message = clang_formatDiagnostic( diagnostic, clang_defaultDiagnosticDisplayOptions() );
                if ( bReportErrors )
                    SW_LOG_ERROR_ID( "ParserContext.ClangError", "%#", clang_getCString( message ) );
                else
                    SW_LOG_TRACE_ID( "ParserContext.ClangNote", "%#", clang_getCString( message ) );
                clang_disposeString( message );
                bHasError = true;
            }
            clang_disposeDiagnostic( diagnostic );
        }

        if ( bHasError && bReportErrors )
            SW_LOG_ERROR_ID( "ParserContext.ParsingFailedErrorsCheck", "Parsing failed with errors. Check include paths with --include." );
        return bHasError == false;
    }
} // namespace sw
