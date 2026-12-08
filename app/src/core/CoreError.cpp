#include "core/CoreError.h"

#include "jiwei_ffi.h"

namespace jiwei
{

namespace coreerror
{

QString last()
{
    const char *text = jiwei_last_error();
    return text != nullptr && text[0] != '\0' ? QString::fromUtf8(text) : QString();
}

bool hasError()
{
    return !last().isEmpty();
}

} // namespace coreerror

} // namespace jiwei
