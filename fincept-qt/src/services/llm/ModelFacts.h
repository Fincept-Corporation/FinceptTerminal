#pragma once
// ModelFacts.h — what is known about one model: read from the provider's own model list
// (ModelListParse), or from its documentation (the table in ModelCatalog.cpp). Qt-free data.

namespace fincept::ai_chat {

struct ModelFacts {
    enum class Reads { Unknown, Yes, No };

    int output_cap = 0;            ///< longest reply in tokens, thinking included; 0 = not known
    int context_window = 0;        ///< tokens it can take in with one request; 0 = not known
    Reads images = Reads::Unknown; ///< pictures in a message
    Reads pdfs = Reads::Unknown;   ///< PDF files in a message, pages as pictures included

    bool operator==(const ModelFacts& o) const {
        return output_cap == o.output_cap && context_window == o.context_window && images == o.images && pdfs == o.pdfs;
    }
    bool operator!=(const ModelFacts& o) const { return !(*this == o); }

    /// Take over what `newer` knows; what it does not know stays as it is.
    void merge(const ModelFacts& newer) {
        if (newer.output_cap > 0)
            output_cap = newer.output_cap;
        if (newer.context_window > 0)
            context_window = newer.context_window;
        if (newer.images != Reads::Unknown)
            images = newer.images;
        if (newer.pdfs != Reads::Unknown)
            pdfs = newer.pdfs;
    }
};

} // namespace fincept::ai_chat
