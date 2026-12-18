/***************************************************************************
  iosutils.mm
  --------------------------------------
  Date                 : Oct 2020
  Copyright            : (C) 2019 by Viktor Sklencar
  Email                : viktor.sklencar@lutraconsulting.co.uk
 ***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include <UIKit/UIKit.h>
#include <sys/utsname.h>
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#include <CoreHaptics/CoreHaptics.h>
#import <AVFoundation/AVFoundation.h>
#include <QString>
#include "iosutils.h"
#include "coreutils.h"
#include "debuglogger.h"

static NSUncaughtExceptionHandler *sPreviousExceptionHandler = nullptr;

void IosUtils::setIdleTimerDisabled()
{
  [[UIApplication sharedApplication] setIdleTimerDisabled:YES];
}

void IosUtils::setAudioSessionMixWithOthers()
{
  // The default category (SoloAmbient) interrupts other apps' audio (e.g. Spotify) as soon
  // as any audio unit starts, which Qt Multimedia's SoundEffect does even without playing.
  NSError *error = nil;
  if ( ![[AVAudioSession sharedInstance] setCategory:AVAudioSessionCategoryAmbient error:&error] )
  {
    NSLog( @"Failed to set audio session category: %@", error );
  }
}

QString IosUtils::getManufacturerImpl()
{
  return "APPLE INC.";
}

QString IosUtils::getDeviceModelImpl()
{
  struct utsname systemInfo;
  uname( &systemInfo );
  QString deviceModel = QString::fromUtf8( systemInfo.machine );
  return deviceModel.toUpper();
}

@interface FileOpener : UIViewController <UIDocumentInteractionControllerDelegate>
@end

@implementation FileOpener

- ( UIViewController * )documentInteractionControllerViewControllerForPreview:( UIDocumentInteractionController * )ctrl
{
  return self;
}

@end

QString IosUtils::systemLanguageImpl()
{
  // NSLocale (and so QLocale::system()) reports the per-app language when the user set one in the iOS settings.
  // The per-app language is stored in the app's own preferences, the global preferences keep the device language.
  id value = CFBridgingRelease( CFPreferencesCopyValue( CFSTR( "AppleLanguages" ), kCFPreferencesAnyApplication,
                                kCFPreferencesCurrentUser, kCFPreferencesAnyHost ) );
  if ( ![value isKindOfClass:[NSArray class]] || [value count] == 0 )
    return QString();

  NSString *languageCode = [[NSLocale localeWithLocaleIdentifier:[value firstObject]] languageCode];
  if ( languageCode.length == 0 )
    return QString();

  // The region is set separately from the language, the per-app language does not change it
  NSString *regionCode = [[NSLocale currentLocale] countryCode];
  if ( regionCode.length == 0 )
    return QString::fromNSString( languageCode );

  return QStringLiteral( "%1_%2" ).arg( QString::fromNSString( languageCode ), QString::fromNSString( regionCode ) );
}

bool IosUtils::openFileImpl( const QString &filePath )
{
  static FileOpener *viewer = nil;
  NSURL *resourceURL = [NSURL fileURLWithPath:filePath.toNSString()];

  UIDocumentInteractionController *interactionCtrl = [UIDocumentInteractionController interactionControllerWithURL:resourceURL];
  UIViewController *rootViewController = [[[[UIApplication sharedApplication] windows] firstObject] rootViewController];

  viewer = [[FileOpener alloc] init];
  [rootViewController addChildViewController: viewer];
  interactionCtrl.delegate = ( id<UIDocumentInteractionControllerDelegate> )viewer;

  if ( ![interactionCtrl presentPreviewAnimated:NO] )
  {
    if ( ![interactionCtrl presentOptionsMenuFromRect:CGRectZero inView:viewer.view animated:NO] )
    {
      return false;
    }
  }

  return true;
}

static UIImpactFeedbackGenerator *impactGenerator()
{
  // the generator is created once and kept prepared, so that the tap has no latency
  static UIImpactFeedbackGenerator *generator = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleMedium];
  return generator;
}

void IosUtils::prepareImpactFeedback()
{
  [impactGenerator() prepare];
}

void IosUtils::impactFeedback()
{
  UIImpactFeedbackGenerator *generator = impactGenerator();
  [generator impactOccurred];
  [generator prepare];
}

void IosUtils::logSystemEvents()
{
  NSNotificationCenter *center = [NSNotificationCenter defaultCenter];

  [center addObserverForName:UIApplicationDidReceiveMemoryWarningNotification object:nil queue:nil usingBlock: ^ ( NSNotification * )
  {
    CoreUtils::log( QStringLiteral( "iOS" ), QStringLiteral( "LOW MEMORY WARNING | %1" ).arg( DebugLogger::memoryInfo() ) );
  }];

  [center addObserverForName:NSProcessInfoThermalStateDidChangeNotification object:nil queue:nil usingBlock: ^ ( NSNotification * )
  {
    const int state = static_cast<int>( [[NSProcessInfo processInfo] thermalState] );
    CoreUtils::log( QStringLiteral( "iOS" ), QStringLiteral( "thermal state=%1 (0 nominal, 1 fair, 2 serious, 3 critical)" ).arg( state ) );
  }];

  [center addObserverForName:NSProcessInfoPowerStateDidChangeNotification object:nil queue:nil usingBlock: ^ ( NSNotification * )
  {
    const bool enabled = [[NSProcessInfo processInfo] isLowPowerModeEnabled];
    CoreUtils::log( QStringLiteral( "iOS" ), QStringLiteral( "low power mode=%1" ).arg( enabled ) );
  }];

  sPreviousExceptionHandler = NSGetUncaughtExceptionHandler();
  NSSetUncaughtExceptionHandler( []( NSException * exception )
  {
    CoreUtils::log( QStringLiteral( "Crash" ), QStringLiteral( "Uncaught NSException %1: %2\n%3" )
                    .arg( QString::fromNSString( exception.name ),
                          QString::fromNSString( exception.reason ),
                          QString::fromNSString( [exception.callStackSymbols componentsJoinedByString:@"\n"] ) ) );
    if ( sPreviousExceptionHandler )
    {
      sPreviousExceptionHandler( exception );
    }
  } );
}

void IosUtils::vibrate()
{
  if ( @available( iOS 13.0, * ) )
  {
    // initialize engine
    NSError *errorEngine;
    CHHapticEngine *engine = [[CHHapticEngine alloc] initAndReturnError:&errorEngine];

    if ( !engine )
    {
      NSLog( @"Failed to initialize haptic engine: %@", errorEngine );
      return;
    }
    [engine startWithCompletionHandler: ^ ( NSError * startError )
    {
      // vibration pattern (single tap)
      NSDictionary *hapticDict = @
      {
      CHHapticPatternKeyPattern: @[
        @{
        CHHapticPatternKeyEvent: @{
          CHHapticPatternKeyEventType: CHHapticEventTypeHapticTransient,
          CHHapticPatternKeyTime: @( CHHapticTimeImmediate ),
          CHHapticPatternKeyEventDuration: @1.0
          },
        },
        ],
      };

      // initialize patter from dictionary
      NSError *error;
      CHHapticPattern *pattern = [[CHHapticPattern alloc] initWithDictionary:hapticDict error:&error];

      id<CHHapticPatternPlayer> player = [engine createPlayerWithPattern:pattern error:&error];


      [player startAtTime:0 error:&error];
    }];
  }
}
