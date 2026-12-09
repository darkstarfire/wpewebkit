/*
 * Copyright (C) 2012 Igalia S.L.
 * Copyright (C) 2026 Jangada
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. AND ITS CONTRIBUTORS ``AS IS''
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL APPLE INC. OR ITS CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGE.
 */

#pragma once

#if PLATFORM(WPE)

#include "PrintInfo.h"
#include <WebCore/SharedBuffer.h>
#include <glib.h>
#include <wtf/CompletionHandler.h>
#include <wtf/Noncopyable.h>
#include <wtf/RefPtr.h>
#include <wtf/TZoneMalloc.h>
#include <wtf/Vector.h>

WTF_IGNORE_WARNINGS_IN_THIRD_PARTY_CODE_BEGIN
#include <skia/core/SkPicture.h>
#include <skia/core/SkRefCnt.h>
WTF_IGNORE_WARNINGS_IN_THIRD_PARTY_CODE_END

namespace WebCore {
class PrintContext;
class ResourceError;
}

namespace WebKit {

// Draws the pages of a PrintContext into a vector PDF with Skia (the same
// drawing as the GTK port, without GtkPrintSettings/GtkPageSetup: the sheet,
// margins and scale come in the PrintInfo). Copies, page ranges and n-up are
// left to whoever sends the PDF to a printer.
//
// The completion handler is always called exactly once: with the PDF, with an
// error, or with a "cancelled" error when the operation is destroyed before
// finishing (the page closed, or the UI process ended printing).
class WebPrintOperationWPE {
    WTF_MAKE_TZONE_ALLOCATED(WebPrintOperationWPE);
    WTF_MAKE_NONCOPYABLE(WebPrintOperationWPE);
public:
    using PrintCompletionHandler = CompletionHandler<void(RefPtr<WebCore::FragmentedSharedBuffer>&&, WebCore::ResourceError&&)>;

    explicit WebPrintOperationWPE(const PrintInfo&);
    ~WebPrintOperationWPE();

    void startPrint(WebCore::PrintContext*, PrintCompletionHandler&&);

private:
    static gboolean renderPagesIdle(gpointer);
    bool renderNextPage();
    void renderPage(size_t pageIndex);
    void finish();
    void fail(const String& description);
    void complete(RefPtr<WebCore::FragmentedSharedBuffer>&&, WebCore::ResourceError&&);
    URL frameURL() const;

    PrintInfo m_printInfo;
    RefPtr<WebCore::PrintContext> m_printContext;
    PrintCompletionHandler m_completionHandler;
    Vector<sk_sp<SkPicture>> m_pages;
    size_t m_nextPage { 0 };
    unsigned m_idleSourceID { 0 };
};

} // namespace WebKit

#endif // PLATFORM(WPE)
