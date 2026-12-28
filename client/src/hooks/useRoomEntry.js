import { useNavigate } from 'react-router-dom';
import { useSession } from '../net/session';

/** Ba cách vào phòng, dùng chung cho sảnh, màn tìm trận và kết quả. Lỗi được ném ra để nơi gọi hiện thông báo. */
export default function useRoomEntry() {
  const navigate = useNavigate();
  const { room, request } = useSession();

  const createRoom = async (mode = 'classic') => {
    if (!room) await request('ROOM_CREATE', { mode });
    navigate('/custom');
  };
  const openTeam = async (mode) => {
    await request('PARTY_CREATE', { mode });
    navigate(`/room/${mode}`);
  };
  // Một ô nhập cho mọi loại phòng, server trả partyId nếu mã thuộc phòng tổ đội.
  const joinByCode = async (code) => {
    const joined = await request('ROOM_JOIN', { code });
    navigate(joined.partyId ? `/room/${joined.mode}` : '/custom');
  };
  return { createRoom, openTeam, joinByCode };
}
