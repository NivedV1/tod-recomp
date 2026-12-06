// Standalone regression probe using generated metadata.
// Build with C++17 and run the resulting executable.
// Then run /tmp/test_block_info_lifetime.
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <optional>

namespace
{
struct BlockInfo
{
    std::size_t bytes = 0;
};

// Model of the observed failure with explicitly initialized flags. A null
// lookup is observed directly so the probe need not dereference it.
class FlagDependentFolder
{
public:
    void Select(unsigned id)
    {
        if (id == id_)
            return;
        id_ = id;
        if (needsMetadata_)
            metadata_.emplace();
        else
            metadata_.reset();
    }

    BlockInfo* Metadata() { return metadata_ ? &*metadata_ : nullptr; }

private:
    unsigned id_ = 0;
    bool needsMetadata_ = false;
    std::optional<BlockInfo> metadata_;
};

// A nonzero selection is the sole owner of its metadata. Re-selecting the
// same ID preserves metadata. Selecting a different ID starts a fresh block.
class Folder
{
public:
    void Select(unsigned id)
    {
        if (id == id_)
            return;
        id_ = id;
        if (id != 0)
            metadata_.emplace();
        else
            metadata_.reset();
    }

    BlockInfo* Metadata() { return metadata_ ? &*metadata_ : nullptr; }

private:
    unsigned id_ = 0;
    std::optional<BlockInfo> metadata_;
};

bool RecordSize(BlockInfo* metadata, std::size_t bytes)
{
    if (!metadata)
        return false;
    metadata->bytes = bytes;
    return true;
}
}

int main()
{
    FlagDependentFolder original;
    original.Select(1);
    assert(!RecordSize(original.Metadata(), 128));

    Folder folder;
    assert(!folder.Metadata());
    folder.Select(1);
    assert(RecordSize(folder.Metadata(), 128));
    folder.Select(1);
    assert(folder.Metadata() && folder.Metadata()->bytes == 128);

    folder.Select(2);
    assert(folder.Metadata() && folder.Metadata()->bytes == 0);
    assert(RecordSize(folder.Metadata(), 256));

    folder.Select(0);
    assert(!RecordSize(folder.Metadata(), 512));
    folder.Select(0);
    assert(!folder.Metadata());

    folder.Select(2);
    assert(folder.Metadata() && folder.Metadata()->bytes == 0);
    assert(RecordSize(folder.Metadata(), 512));
    std::puts("PASS: initial selection, reselect, switch, clear, and reopen");
}
