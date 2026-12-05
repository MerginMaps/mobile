/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#import "iostrackingbackendimpl.h"

// less accurate positions are ignored
static const CLLocationAccuracy MAX_HORIZONTAL_ACCURACY_METERS = 20;

@implementation IOSTrackingBackendImpl

-( id )initWithObserver:( IOSTrackingBackend * )iosObserver
{
  if ( ( self = [ super init ] ) )
  {
    mObserver = iosObserver;
  }
  return self;
}

- ( void )dealloc
{
  if ( mManager )
  {
    [mManager stopUpdatingLocation];
    [mManager release];
    mManager = nil;
  }

  if ( mObserver )
  {
    mObserver = nil;
  }

  [super dealloc];
}

-( NSString * ) setup:( double )distanceFilter
{
  NSString *response = @"";

  if ( mManager == nil )
  {
    mManager = [[ CLLocationManager alloc ] init ];

    response = [response stringByAppendingString:@"Info: Built location manager!"];
  }

  if ( [CLLocationManager authorizationStatus] == kCLAuthorizationStatusNotDetermined )
  {
    [mManager requestWhenInUseAuthorization];

    response = [response stringByAppendingString:@" Info: Requested authorization!"];
  }
  else
  {
    response = [response stringByAppendingString:@" Info: Did not request authorization, other state"];
  }

  response = [response stringByAppendingString:@" Requested location"];

  mManager.distanceFilter = distanceFilter;
  mManager.delegate = self;

  // iOS pauses updates when it thinks the user is stationary and never resumes them in the background
  mManager.pausesLocationUpdatesAutomatically = NO;
  mManager.activityType = CLActivityTypeFitness;

  // must be set before the updates start, otherwise they stop once the app goes to the background
  mManager.allowsBackgroundLocationUpdates = YES;

  [mManager startUpdatingLocation];

  response = [response stringByAppendingString:@" Started updates"];

  return response;
}

- ( void )locationManager:( CLLocationManager * )manager didUpdateLocations:( NSArray<CLLocation *> * )locations
{
  // iOS can deliver several locations at once (e.g. when updates were deferred in the background), oldest first
  for ( CLLocation * location in locations )
  {
    // ignore invalid and inaccurate positions, e.g. coarse network positions while GPS is starting
    if ( location.horizontalAccuracy < 0 || location.horizontalAccuracy > MAX_HORIZONTAL_ACCURACY_METERS )
    {
      continue;
    }

    // ignore positions without a height, e.g. network positions; a negative vertical accuracy means the altitude is invalid
    if ( location.verticalAccuracy < 0 )
    {
      continue;
    }

    // tracked positions carry WGS84 ellipsoidal heights, like the tracked geometry's CRS says
    // M is the time of the position itself, which can be older than now when iOS delivers a batch
    mObserver->positionUpdate( location.coordinate.longitude, location.coordinate.latitude, location.ellipsoidalAltitude, location.timestamp.timeIntervalSince1970 );
  }
}

- ( void )locationManager:( CLLocationManager * )manager didFailWithError:( NSError * )error
{

  NSString *message = [NSString stringWithFormat:@"%@ %@", @"Error:", error.localizedDescription];

  if ( error.code == kCLErrorDenied )
  {
    // permission is not denied, do not try again
    [mManager stopUpdatingLocation];
    mObserver->stopTrying( message );
  }
  else
  {
    // some other error, but we can continue reading location
    mObserver->logError( message );
  }
}

@end
