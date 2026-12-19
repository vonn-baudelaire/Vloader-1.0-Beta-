





















#pragma once
#include <cstddef>
#include <vector>

namespace vloader_texfind {

using FindFn = void* (*)(const char*);

struct Chain {
    std::vector<FindFn> fns; 

    
    
    bool Add(FindFn fn, FindFn self)
    {
        if (!fn || fn == self) return false;
        for (FindFn f : fns)
            if (f == fn) return false;
        fns.push_back(fn);
        return true;
    }

    size_t size() const { return fns.size(); }

    
    
    
    
    void* Call(const char* name, int* servedBy = nullptr) const
    {
        if (servedBy) *servedBy = -1;
        for (size_t i = fns.size(); i-- > 0;)
        {
            if (void* tex = fns[i](name))
            {
                if (servedBy) *servedBy = static_cast<int>(i);
                return tex;
            }
        }
        return nullptr;
    }

    
    
    
    
    static bool MakeLower(const char* name, char* buf, size_t bufSize)
    {
        if (!name || !buf || bufSize < 2) return false;
        bool changed = false;
        size_t i = 0;
        for (; name[i]; i++)
        {
            if (i + 1 >= bufSize) return false; 
            char ch = name[i];
            if (ch >= 'A' && ch <= 'Z')
            {
                ch = static_cast<char>(ch - 'A' + 'a');
                changed = true;
            }
            buf[i] = ch;
        }
        buf[i] = '\0';
        return changed;
    }

    
    
    
    void* CallLower(const char* name, int* servedBy = nullptr) const
    {
        char lower[64];
        if (!MakeLower(name, lower, sizeof(lower)))
        {
            if (servedBy) *servedBy = -1;
            return nullptr;
        }
        return Call(lower, servedBy);
    }
};

} 
