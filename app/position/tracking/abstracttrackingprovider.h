/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef ABSTRACTTRACKINGPROVIDER_H
#define ABSTRACTTRACKINGPROVIDER_H

#include <QObject>

#include "trackingtypes.h"

/**
 * A tracking provider records positions of a tracking session into the tracking store.
 *
 * Commands go one way, from the tracking controller to the provider. Everything the provider
 * produces (positions, state changes, events, diagnostics) goes only to the store, through its own
 * store connection; the controller reads it back from there. This keeps the controller the same
 * whether the provider runs in-process (desktop, iOS) or in another process (Android service).
 *
 * Every command writes the state change and its event in one transaction.
 */
class AbstractTrackingProvider : public QObject
{
    Q_OBJECT

  public:
    explicit AbstractTrackingProvider( QObject *parent = nullptr );
    ~AbstractTrackingProvider() override;

    //! Short name of the provider, for diagnostics
    virtual QString name() const = 0;

    /**
     * Starts recording into the session \a sessionId, which the controller has already created
     * (or which was interrupted and is being resumed). Writes "provider_started".
     */
    virtual bool start( qint64 sessionId ) = 0;

    //! Pauses recording; writes "pause" with \a origin
    virtual bool pause( Tracking::EventOrigin origin ) = 0;

    //! Resumes a paused session in a new stretch; writes "resume" with \a origin
    virtual bool resume( Tracking::EventOrigin origin ) = 0;

    //! Stops recording; writes "stop" with \a origin. The session stays in the store as "stopped".
    virtual bool stop( Tracking::EventOrigin origin ) = 0;

    //! True while the provider is recording or paused a session
    virtual bool isAlive() const = 0;
};

#endif // ABSTRACTTRACKINGPROVIDER_H
