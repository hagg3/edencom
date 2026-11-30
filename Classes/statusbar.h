//
//  statusbar.h
//  prototype
//
//  Created by Ari Ronen on 11/9/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//
#ifndef Eden_statusbar_h
#define Eden_statusbar_h



#include "Graphics.h"
#include <string>

namespace GLW { class Toast; }

class statusbar {
public:
    statusbar(CGRect rect);
    ~statusbar();
    // N.5.11: draw as the GL kit's toast (GLWidgets.h) instead of the stock line — the
    // stock line was hard to read and printed twice at the screen's opposite ends. Hud's bar
    // opts in. A bar without a toast (Menu's) only holds its message: render() draws nothing and
    // the screen draws current() itself. Modified from stock.
    void useToast();
    void setStatus(const std::string& status, float time);
    void clear();
    void update(float etime);
    void render();
    // Stage 5.6: the live message (NULL once its time ran out), for a screen that draws the
    // status line itself in the GL widget kit instead of through render(). G.2b-2: a std::string
    // (was a retained NSString*); hasMessage stands for the old non-nil pointer.
    const std::string* current() const { return (hasMessage&&textlife>0)?&message:NULL; }
    CGRect pos;
private:
    void clearText();
    std::string message;
    bool hasMessage;
	float textlife;
    GLW::Toast* toast;
};

#endif
