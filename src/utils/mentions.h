#pragma once
#include <QString>

/// @mentions of other papers in a comment, named by their file name.
namespace Mentions {

/// "Attention Is All You Need.pdf" → "Attention-Is-All-You-Need".
QString slugFor(const QString& fileName);

}
