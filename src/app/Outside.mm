#import <AppKit/AppKit.h>
#include "Outside.h"

using namespace juce;

static Image imageFrom (NSImage* picture)
{
    if (picture == nil)
        return {};
    NSBitmapImageRep* bitmap = [NSBitmapImageRep imageRepWithData: [picture TIFFRepresentation]];
    NSData* png = [bitmap representationUsingType: NSBitmapImageFileTypePNG properties: @{}];
    return png != nil ? ImageFileFormat::loadFrom ([png bytes], (size_t) [png length]) : Image();
}

Pasted pasted()
{
    Pasted p;
    @autoreleasepool
    {
        NSPasteboard* board = [NSPasteboard generalPasteboard];
        NSArray* urls = [board readObjectsForClasses: @[[NSURL class]] options: @{ NSPasteboardURLReadingFileURLsOnlyKey: @YES }];
        for (NSURL* url in urls)
            if (const File f (String::fromUTF8 ([[url path] UTF8String])); f.existsAsFile())
                p.files.add (f);
        if (p.files.isEmpty() && [board stringForType: NSPasteboardTypeString] == nil && [NSImage canInitWithPasteboard: board])
        {
            NSImage* picture = [[NSImage alloc] initWithPasteboard: board];
            p.picture = imageFrom (picture);
           #if ! __has_feature(objc_arc)
            [picture release];
           #endif
        }
    }
    return p;
}

Image loadPicture (const File& file)
{
    if (auto image = ImageFileFormat::loadFrom (file); image.isValid())
        return image;
    @autoreleasepool
    {
        NSImage* picture = [[NSImage alloc] initWithContentsOfFile: [NSString stringWithUTF8String: file.getFullPathName().toRawUTF8()]];
        const auto image = imageFrom (picture);
       #if ! __has_feature(objc_arc)
        [picture release];
       #endif
        return image;
    }
}
