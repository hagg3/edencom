//
//  statusbar.m
//  prototype
//
//  Created by Ari Ronen on 11/9/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//

#include "statusbar.h"
#include "Globals.h"
#include "GLWidgets.h"

static const int thresh=1000; //beyond this don't erase text ever.


statusbar::statusbar(CGRect rect){
    pos=rect;
    hasMessage=false;
    textlife=0;
    toast=NULL;
}
statusbar::~statusbar(){
    clear();
    delete toast;
}
void statusbar::useToast(){
    if(!toast)toast=new GLW::Toast();
}

void statusbar::setStatus(const std::string& status,float time){
   if(hasMessage&&status==message){
        textlife=time;
        if(toast)toast->show(status.c_str(),time);   // re-shows it if it had expired
        return;
                     
    }
    
    clearText();   // not clear(): new text on a showing toast must not restart its fade-in
	message=status;   // G.2b-2: a copy (was a retained NSString*)
    hasMessage=true;
    if(toast){
        toast->show(message.c_str(),time);
    }
	textlife=time;
   
	//printg("message set:%s time:%f\n",[message cString],textlife);
}
void statusbar::clear(){
    clearText();
    if(toast)toast->clear();
}
void statusbar::clearText(){
    message.clear();
    hasMessage=false;
}
void statusbar::update(float etime){
	if(textlife<thresh)
	textlife-=etime;
    if(toast)toast->update(etime);
    
   // printg("message update set:%s time:%f\n",[message cString],textlife);
}
void statusbar::render(){
    // The stock raster line (a Texture2D per message, drawn black then white) is gone: Hud's bar
    // is a toast, and Menu's draws its message through the kit (current()).
    if(toast)toast->render();
}
