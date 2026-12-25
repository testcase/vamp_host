// Copyright 2026 Todd Ingalls. All rights reserved.
// Use of this source code is governed by the MIT License found in the License.md file.

/// @file
/// Shared declarations for the vamp package's objects.
///
/// MIN_DISCUSSION declares the class discussion member the reference
/// page generator turns into a <discussion> element (see
/// source/tools/docgen/vamp_docgen.hpp). The macro indirection keeps
/// the object source buildable even if the doc layer is patched away,
/// the same way mlmat does it (shared/mlmat.hpp).

#ifndef VAMP_HPP
#define VAMP_HPP

#ifndef MIN_DISCUSSION
#define MIN_DISCUSSION static constexpr const char* class_discussion
#endif

#endif // VAMP_HPP
