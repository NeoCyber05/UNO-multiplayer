import { createContext, useCallback, useContext, useEffect, useMemo, useReducer, useRef } from 'react';
import { createBridge } from './bridge';
import { initialSession, resumeWithToken, sessionReducer, stateEvents } from './sessionState';

const SessionContext = createContext(null);

export function SessionProvider({ children }) {
  const bridge = useMemo(() => createBridge(window), []);
  const tokenRef = useRef(null);
  const [state, dispatch] = useReducer(sessionReducer, initialSession);
  const receive = useCallback((type, payload) => {
    dispatch({ type, payload, receivedAt: performance.now() });
  }, []);

  useEffect(() => {
    const unsubscribe = stateEvents.map((type) => bridge.subscribe(type, (payload) => {
      receive(type, payload);
      if (type === 'CONNECTION_STATE' && payload?.status === 'connected') {
        resumeWithToken(bridge, tokenRef, receive);
      }
    }));
    bridge.start();
    // Desktop replies with the current CONNECTION_STATE, which may have changed before we listened.
    if (bridge.available()) bridge.announceReady();
    else receive('CONNECTION_STATE', { status: 'unavailable' });
    return () => {
      unsubscribe.forEach((stop) => stop());
      bridge.stop();
    };
  }, [bridge, receive]);

  const userId = state.me?.userId;
  const connection = state.connection;
  useEffect(() => {
    if (!userId || connection !== 'connected') return;
    let disposed = false;
    bridge.request('FRIEND_LIST').then((payload) => {
      if (!disposed && Array.isArray(payload?.friends)) receive('FRIEND_STATE', payload);
    }).catch(() => {
      // The friends drawer handles errors from an explicit refresh.
    });
    return () => { disposed = true; };
  }, [bridge, connection, receive, userId]);

  const request = useCallback(async (type, payload) => {
    let response;
    try {
      response = await bridge.request(type, payload);
    } catch (error) {
      // Server đã bỏ lời mời khi phòng mất, phòng đầy hoặc quá hạn. Các lỗi khác vẫn cho thử lại.
      if (type === 'INVITE_REPLY' && (error.code === 'NOT_FOUND' || error.code === 'ROOM_FULL')) {
        receive('INVITE_EXPIRED', payload.inviteId);
      }
      if (type === 'SEAT_SWAP_REPLY' && error.code === 'NOT_FOUND') receive('SEAT_SWAP_ANSWERED', payload.userId);
      throw error;
    }
    if (type === 'LOGIN') {
      if (response.token) tokenRef.current = response.token;
      if (response.me) receive('AUTH_OK', response.me);
    }
    if (type === 'LOGOUT') {
      tokenRef.current = null;
      receive('AUTH_CLEAR');
    }
    if (type === 'ROOM_LEAVE') receive('ROOM_STATE', null);
    if (type === 'PARTY_LEAVE') receive('PARTY_STATE', null);
    if (type === 'QUEUE_LEAVE') receive('QUEUE_STATE', null);
    if (type === 'MATCH_LEAVE') receive('MATCH_LEFT', response);
    if (type === 'INVITE_SEND') receive('INVITE_SENT', { ...payload, inviteId: response.inviteId });
    if (type === 'SEAT_SWAP_REPLY') receive('SEAT_SWAP_ANSWERED', payload.userId);
    if (type === 'INVITE_REPLY') receive('INVITE_RESULT', { inviteId: payload.inviteId, accepted: payload.accept });
    if (type === 'PROFILE_UPDATE' && response?.profile) receive('PROFILE_STATE', response.profile);
    return response;
  }, [bridge, receive]);

  return <SessionContext.Provider value={{ ...state, request, receive }}>{children}</SessionContext.Provider>;
}

export function useSession() {
  return useContext(SessionContext);
}
