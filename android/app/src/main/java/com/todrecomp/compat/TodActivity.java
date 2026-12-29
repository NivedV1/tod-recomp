package com.todrecomp.compat;

import org.libsdl.app.SDLActivity;

public class TodActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {
            "SDL2",
            "main"
        };
    }
}
